#include "Skin/Loader.h"

#include "STL.h"
#include "Skin/Archives.h"
#include "Skin/Distribution.h"
#include "Skin/Packs.h"

namespace {
    using Clock = std::chrono::steady_clock;
    using Textures = std::vector<RE::NiPointer<RE::NiTexture>>;

    // A load that never ends doesn't keep the skin waiting
    constexpr auto kMaxWait{std::chrono::seconds{30}};

    struct Waiting {
        RE::ActorHandle actor;
        RE::FormID formID{0};
        bool firstPerson{false};
        std::string source;
        std::string skin;
        Textures textures;
        std::uint64_t job{0};
        Clock::time_point start;
    };

    // Only the main thread uses these
    std::vector<Waiting> g_waiting;
    // Read by the threads that put swaps off too, a swap asked for in the menu is loaded first
    std::atomic<bool> g_pumping{false};

    // Nobody plays during a loading screen, so swaps load their textures right away and the reads go at full speed
    std::atomic<bool> g_loadingScreen{false};

    // Jobs for what the menu shows, the loader reads at full speed while one waits
    std::atomic<int> g_urgentJobs{0};
    // A swap run again after its load doesn't wait again
    bool g_finishing{false};

    // A swap can't load textures from disk, the frame can wait for it, even for the game's thread that builds actors.
    // It's put off until a thread of ours has them in memory, then done again in a task
    struct Deferred {
        RE::ActorHandle actor;
        RE::FormID formID{0};
        bool firstPerson{false};
        std::string source;
        std::vector<std::string> paths;
        Textures textures;
        std::uint64_t job{0};
        Clock::time_point start;
        // Asked for in the menu, or waited on by the menu when it closed. It keeps loading first through merges and
        // retries
        bool urgent{false};
    };

    std::mutex g_deferredLock;
    std::vector<Deferred> g_deferred;
    // Actors the game's background thread is building, a put off swap waits for them
    std::unordered_multiset<RE::FormID> g_building;

    thread_local bool t_finishingDeferred{false};
    thread_local bool t_urgent{false};

    // What the menu was waiting for when it closed, like a pick, is put off but keeps loading first
    class Urgent {
    public:
        Urgent() : previous{std::exchange(t_urgent, true)} {}
        ~Urgent() { t_urgent = previous; }

        Urgent(const Urgent&) = delete;
        Urgent(Urgent&&) = delete;
        Urgent& operator=(const Urgent&) = delete;
        Urgent& operator=(Urgent&&) = delete;

    private:
        bool previous;
    };

    // How long a put off swap waits before it looks again at an actor still being built
    constexpr auto kRetryDelay{std::chrono::milliseconds{50}};

    // The game only gives textures it has in memory and a stand in for the rest, so a thread of ours loads them
    // These are shared with that thread
    struct Job {
        std::uint64_t id{0};
        std::vector<std::string> paths;
        bool deferred{false};
        bool urgent{false};
    };

    std::mutex g_lock;
    std::condition_variable g_wake;
    std::deque<Job> g_jobs;
    std::vector<std::pair<Clock::time_point, Job>> g_delayed;
    std::unordered_set<std::uint64_t> g_wanted;
    std::vector<std::pair<std::uint64_t, Textures>> g_done;
    bool g_started{false};
    std::uint64_t g_lastJob{0};

    void FinishDeferred(std::uint64_t a_job, Textures a_loaded);

    RE::NiTexture* GetStandIn();

    // The game's own paths start under textures and are in the system's code page, loose pack paths are UTF-8. A path
    // that can't be converted, like an archive pack's name in the code page, has no loose file to look for, and
    // nothing may throw on the loader thread
    void OpenLooseFile(std::ifstream& a_stream, const std::string& a_path) {
        try {
            const auto normalized{Skin::Packs::Normalize(a_path)};
            const auto relative{Skin::Packs::TexturesRelative(normalized)};
            const auto file{
                Skin::Packs::IsPackPath(a_path)
                    ? fs::path{std::u8string{reinterpret_cast<const char8_t*>(relative.data()), relative.size()}}
                    : fs::path{relative}};

            a_stream.open(fs::path{"Data"} / "textures" / file, std::ios::binary);
        } catch (const std::exception&) {
        }
    }

    // The game holds a lock the frame needs while it reads a texture from disk. Read first, the file is in the
    // system's cache and the game's own load is short. At background priority, the game's own reads go first
    void ReadFile(const std::string& a_path, const bool a_background) {
        std::ifstream stream;

        OpenLooseFile(stream, a_path);

        std::uint64_t left{(std::numeric_limits<std::uint64_t>::max)()};

        // Not open when it isn't a loose file, or its path couldn't be converted. Then it may be in an archive
        if (!stream.is_open()) {
            const auto location{Skin::Archives::FindPackFile(a_path)};

            if (!location) return;

            stream.open(location->archive, std::ios::binary);
            stream.seekg(location->offset);
            left = location->size;
        }

        static thread_local std::vector<char> buffer(std::size_t{4} << 20);

        if (a_background) {
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
        }

        while (stream && left > 0) {
            stream.read(buffer.data(), static_cast<std::streamsize>((std::min)(left, std::uint64_t{buffer.size()})));
            left -= (std::min)(left, static_cast<std::uint64_t>(stream.gcount()));
        }

        // Never at a low priority while holding the game's lock
        if (a_background) {
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
        }
    }

    bool IsWanted(const std::uint64_t a_job) {
        std::lock_guard lock{g_lock};

        return g_wanted.contains(a_job);
    }

    // Under g_lock. A job the player is waiting for goes first, and the reads go at full speed while one waits
    void QueueJob(Job&& a_job) {
        if (a_job.urgent) {
            ++g_urgentJobs;
            g_jobs.push_front(std::move(a_job));
        } else {
            g_jobs.push_back(std::move(a_job));
        }
    }

    // Loads one job at a time, the newest skin asked for gets through quickly since the older ones stop
    void LoadJobs() {
        while (true) {
            Job job;

            {
                std::unique_lock lock{g_lock};

                while (true) {
                    // Retries that are due join the queue, so a busy queue can't hold them back
                    const auto now{Clock::now()};

                    for (auto delayed{g_delayed.begin()}; delayed != g_delayed.end();) {
                        if (delayed->first <= now) {
                            QueueJob(std::move(delayed->second));
                            delayed = g_delayed.erase(delayed);
                        } else {
                            ++delayed;
                        }
                    }

                    if (!g_jobs.empty()) break;

                    if (g_delayed.empty()) {
                        g_wake.wait(lock);
                        continue;
                    }

                    // A copy, the vector can grow and move while this waits
                    const auto next{
                        std::ranges::min_element(g_delayed, {}, &std::pair<Clock::time_point, Job>::first)->first};

                    g_wake.wait_until(lock, next);
                }

                job = std::move(g_jobs.front());
                g_jobs.pop_front();
            }

            if (job.urgent) {
                --g_urgentJobs;
            }

            Textures textures;

            for (const auto& path : job.paths) {
                if (!IsWanted(job.id)) break;

                RE::NiPointer<RE::NiTexture> texture;
                RE::BSShaderManager::GetTexture(path.c_str(), false, texture, false);

                if (texture && texture.get() != GetStandIn()) {
                    textures.push_back(std::move(texture));
                    continue;
                }

                ReadFile(path, !job.urgent && g_urgentJobs == 0 && !g_loadingScreen);
                RE::BSShaderManager::GetTexture(path.c_str(), true, texture, false);

                if (texture) {
                    textures.push_back(std::move(texture));
                }
            }

            // Held by the task until the swap holds them
            if (job.deferred) {
                SKSE::GetTaskInterface()->AddTask(
                    [id{job.id}, textures{std::move(textures)}]() mutable { FinishDeferred(id, std::move(textures)); });
                continue;
            }

            // Handed to the main thread, which lets go of them. A dropped job's textures are let go of in a task
            std::unique_lock lock{g_lock};

            if (g_wanted.contains(job.id)) {
                g_done.emplace_back(job.id, std::move(textures));
                continue;
            }

            lock.unlock();

            if (!textures.empty()) {
                SKSE::GetTaskInterface()->AddTask([textures{std::move(textures)}] {});
            }
        }
    }

    std::uint64_t StartJob(std::vector<std::string> a_paths, const bool a_deferred, const bool a_urgent,
                           const std::chrono::milliseconds a_delay = {}) {
        std::uint64_t id{0};

        {
            std::lock_guard lock{g_lock};

            if (!g_started) {
                g_started = true;
                std::thread{LoadJobs}.detach();
            }

            id = ++g_lastJob;
            g_wanted.insert(id);

            Job job{.id = id, .paths = std::move(a_paths), .deferred = a_deferred, .urgent = a_urgent};

            if (a_delay.count() > 0) {
                g_delayed.emplace_back(Clock::now() + a_delay, std::move(job));
            } else {
                QueueJob(std::move(job));
            }
        }

        g_wake.notify_one();

        return id;
    }

    void DropJob(const std::uint64_t a_job) {
        std::lock_guard lock{g_lock};

        g_wanted.erase(a_job);
    }

    RE::NiTexture* GetStandIn() {
        static RE::NiTexture* const standIn{[] {
            RE::NiPointer<RE::NiTexture> texture;
            RE::BSShaderManager::GetTexture("textures\\OSkin\\stand in probe.dds", false, texture, false);

            return texture.get();
        }()};

        return standIn;
    }

    bool IsUnder(const RE::NiAVObject* a_object, const RE::NiAVObject* a_root) {
        for (const auto* node{a_object}; node; node = node->parent) {
            if (node == a_root) return true;
        }

        return false;
    }

    bool IsFirstPerson(RE::Actor* a_actor, const RE::NiAVObject* a_root) {
        const auto* const firstPerson{a_actor->Get3D(true)};

        if (!firstPerson || firstPerson == a_actor->Get3D(false)) return false;

        return IsUnder(a_root, firstPerson);
    }

    void FinishDeferred(const std::uint64_t a_job, Textures a_loaded) {
        Deferred entry;
        RE::NiPointer<RE::Actor> actor;
        RE::NiAVObject* root{nullptr};

        DropJob(a_job);

        {
            std::lock_guard lock{g_deferredLock};

            const auto found{std::ranges::find(g_deferred, a_job, &Deferred::job)};

            if (found == g_deferred.end()) return;

            actor = found->actor.get();
            root = actor ? actor->Get3D(found->firstPerson) : nullptr;

            // Swapping while the game's thread builds the same 3D would change materials it's working on. A build that
            // takes this long is stuck, so the swap is given up rather than done. An actor without 3D gets their skin
            // from the hooks when it's built
            if (actor && g_building.contains(found->formID)) {
                if (Clock::now() - found->start < kMaxWait) {
                    // Kept, so the retry finds them in memory instead of reading them again
                    for (auto& texture : a_loaded) {
                        if (std::ranges::find(found->textures, texture) == found->textures.end()) {
                            found->textures.push_back(std::move(texture));
                        }
                    }

                    found->job = StartJob(found->paths, true, found->urgent, kRetryDelay);

                    return;
                }

                logger::warn("{} {}: still being built after {} s, the put off swap is given up", found->source,
                             actor->GetDisplayFullName(), kMaxWait.count());
                g_deferred.erase(found);

                return;
            }

            entry = std::move(*found);
            g_deferred.erase(found);
        }

        if (!root) return;

        t_finishingDeferred = true;
        Skin::Distribution::ApplyForActor(actor.get(), root, entry.source);
        t_finishingDeferred = false;
    }

    void Replace(const RE::FormID a_formID, const bool a_firstPerson) {
        std::erase_if(g_waiting, [&](const Waiting& a_waiting) {
            const bool same{a_waiting.formID == a_formID && a_waiting.firstPerson == a_firstPerson};

            if (same) {
                DropJob(a_waiting.job);
            }

            return same;
        });
    }

    // Runs the swap again without waiting. What's in memory is shown, anything still missing is put off
    void Finish(Waiting& a_waiting) {
        const auto actor{a_waiting.actor.get()};
        auto* const root{actor ? actor->Get3D(a_waiting.firstPerson) : nullptr};

        if (!root) return;

        // Kept until the swap holds them
        const auto textures{std::move(a_waiting.textures)};

        g_finishing = true;
        Skin::Distribution::ApplyForActor(actor.get(), root, a_waiting.source);
        g_finishing = false;
    }
}  // namespace

void Skin::Loader::Pump() {
    g_pumping = true;

    // Taken each frame, so loads nobody waits for anymore are let go soon
    std::vector<std::pair<std::uint64_t, Textures>> done;

    {
        std::lock_guard lock{g_lock};
        done = std::exchange(g_done, {});
    }

    if (g_waiting.empty()) return;

    auto waiting{std::exchange(g_waiting, {})};

    for (auto& entry : waiting) {
        const auto loaded{std::ranges::find(done, entry.job, &std::pair<std::uint64_t, Textures>::first)};

        if (loaded == done.end() && Clock::now() - entry.start < kMaxWait) {
            g_waiting.push_back(std::move(entry));

            continue;
        }

        DropJob(entry.job);

        if (loaded != done.end()) {
            std::ranges::move(loaded->second, std::back_inserter(entry.textures));
        }

        if (loaded == done.end()) {
            logger::warn("{} {:08X}: the textures of {} took too long to load, what's missing is put off", entry.source,
                         entry.formID, entry.skin);
        }

        Finish(entry);
    }
}

void Skin::Loader::Stop() {
    if (!stl::IsMainThread()) return;

    g_pumping = false;

    auto waiting{std::exchange(g_waiting, {})};

    // The player was looking at these, what's still missing keeps loading first
    const Urgent urgent;

    for (auto& entry : waiting) {
        DropJob(entry.job);
        Finish(entry);
    }

    // Loads that finished for the menu aren't held until it opens again
    std::vector<std::pair<std::uint64_t, Textures>> done;

    {
        std::lock_guard lock{g_lock};

        done = std::exchange(g_done, {});
    }
}

// A put-off swap finishing while the menu is open doesn't wait in the menu again, or a texture that never loads would
// go round every 30 s
bool Skin::Loader::CanWait() { return stl::IsMainThread() && g_pumping && !g_finishing && !t_finishingDeferred; }

bool Skin::Loader::Request(const std::vector<std::string>& a_paths, Textures& a_textures) {
    auto* const standIn{GetStandIn()};
    bool loaded{standIn != nullptr};

    for (const auto& path : a_paths) {
        RE::NiPointer<RE::NiTexture> texture;
        RE::BSShaderManager::GetTexture(path.c_str(), false, texture, false);

        if (!texture || texture.get() == standIn) {
            loaded = false;

            continue;
        }

        a_textures.push_back(std::move(texture));
    }

    return loaded;
}

void Skin::Loader::Wait(RE::Actor* a_actor, RE::NiAVObject* a_root, const std::string_view a_source,
                        const std::string_view a_skin, std::vector<std::string> a_paths, Textures a_textures) {
    const auto formID{a_actor->GetFormID()};
    const bool firstPerson{IsFirstPerson(a_actor, a_root)};

    Replace(formID, firstPerson);

    g_waiting.push_back(Waiting{.actor = a_actor->GetHandle(),
                                .formID = formID,
                                .firstPerson = firstPerson,
                                .source = std::string{a_source},
                                .skin = std::string{a_skin},
                                .textures = std::move(a_textures),
                                .job = StartJob(std::move(a_paths), false, true),
                                .start = Clock::now()});
}

Skin::Loader::BackgroundLoad::BackgroundLoad(const bool a_background, const RE::Actor* a_actor)
    : formID{a_background && a_actor ? a_actor->GetFormID() : 0} {
    if (formID == 0) return;

    std::lock_guard lock{g_deferredLock};

    g_building.insert(formID);
}

Skin::Loader::BackgroundLoad::~BackgroundLoad() {
    if (formID == 0) return;

    std::lock_guard lock{g_deferredLock};

    if (const auto found{g_building.find(formID)}; found != g_building.end()) {
        g_building.erase(found);
    }
}

bool Skin::Loader::MustDefer() { return !CanWait() && !t_finishingDeferred && !g_loadingScreen; }

void Skin::Loader::Install() {
    class LoadingScreenSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent> {
    public:
        RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event,
                                              RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override {
            if (a_event && a_event->menuName == RE::LoadingMenu::MENU_NAME) {
                g_loadingScreen = a_event->opening;
            }

            return RE::BSEventNotifyControl::kContinue;
        }
    };

    static LoadingScreenSink sink;

    if (auto* const ui{RE::UI::GetSingleton()}) {
        ui->AddEventSink<RE::MenuOpenCloseEvent>(&sink);
    }
}

void Skin::Loader::Defer(RE::Actor* a_actor, const RE::NiAVObject* a_root, const std::string_view a_source,
                         std::vector<std::string> a_paths, Textures a_textures) {
    const auto formID{a_actor->GetFormID()};
    const bool firstPerson{IsFirstPerson(a_actor, a_root)};

    std::lock_guard lock{g_deferredLock};

    // Asked for in the menu, or waited on by the menu when it closed
    bool urgent{g_pumping || t_urgent};

    // One swap of the whole 3D does both, so it waits for the textures of both, and loads first if either did
    if (const auto earlier{std::ranges::find_if(g_deferred,
                                                [&](const Deferred& a_deferred) {
                                                    return a_deferred.formID == formID &&
                                                           a_deferred.firstPerson == firstPerson;
                                                })};
        earlier != g_deferred.end()) {
        for (auto& path : earlier->paths) {
            if (std::ranges::find(a_paths, path) == a_paths.end()) {
                a_paths.push_back(std::move(path));
            }
        }

        std::ranges::move(earlier->textures, std::back_inserter(a_textures));
        urgent = urgent || earlier->urgent;
        DropJob(earlier->job);
        g_deferred.erase(earlier);
    }

    auto job{StartJob(a_paths, true, urgent)};

    g_deferred.push_back(Deferred{.actor = a_actor->GetHandle(),
                                  .formID = formID,
                                  .firstPerson = firstPerson,
                                  .source = std::string{a_source},
                                  .paths = std::move(a_paths),
                                  .textures = std::move(a_textures),
                                  .job = job,
                                  .start = Clock::now(),
                                  .urgent = urgent});
}

void Skin::Loader::Forget(RE::Actor* a_actor, RE::NiAVObject* a_root) {
    const bool firstPerson{IsFirstPerson(a_actor, a_root)};

    // Only a swap on the whole 3D stands for the one waiting, not one on a part that was just put on
    if (a_actor->Get3D(firstPerson) != a_root) return;

    Replace(a_actor->GetFormID(), firstPerson);
}

bool Skin::Loader::IsLoading(const RE::FormID a_actor) {
    return std::ranges::any_of(g_waiting, [&](const Waiting& a_waiting) { return a_waiting.formID == a_actor; });
}

ScriptName OSkin Hidden

; OSkin's Papyrus API.
; Skins are called by their name. A skin is either a pack (a folder in Data\Textures\OSkin) or a mix of packs made in
; OSkin's menu. Skin changes are kept in the save. The textures can take a moment to change after the call.

; The version of OSkin's API
Int Function GetVersion() Global Native

; False for actors OSkin never gives skins to, like children, creatures and the preview copies of OSkin's and OBody's
; menus
Bool Function IsSkinnable(Actor a_actor) Global Native

; The actor's skin, picked in the menu or given by the rules. Empty if the actor has the game's skin, if OSkin doesn't
; skin them, or if the rules only gave them some parts (see GetPartPack)
String Function GetSkin(Actor a_actor) Global Native

; True if the actor's skin was picked by hand, in the menu or with SetSkin. A picked skin stays until FollowRules or
; Reroll is called, even when the game's skin was picked
Bool Function IsSkinPickedByHand(Actor a_actor) Global Native

; The pack that a part of the actor's skin comes from. Empty if the part keeps the game's texture. If the pack has no
; file for that part, the game's texture stays too.
; The parts are "diffuse", "normal", "subsurface", "specular", "head", "headNormal", "teeth", "ears", "femaleGenitals"
; and "maleGenitals", like in OSkin's config
String Function GetPartPack(Actor a_actor, String a_part) Global Native

; Gives the actor a skin, the same as picking it in the menu. An empty name gives them the game's skin. Returns false
; if no pack or mix has that name, or if OSkin doesn't skin this actor. It doesn't check that the skin fits the actor's
; sex and body, GetSkinsFor gives the ones that do
Bool Function SetSkin(Actor a_actor, String a_skin) Global Native

; Removes the skin picked by hand, so the actor gets their skin from the rules again. It's the same skin they had
; before the pick
Function FollowRules(Actor a_actor) Global Native

; Removes the skin picked by hand and gives the actor new random picks from the rules, like the re-roll in the menu
Function Reroll(Actor a_actor) Global Native

; Puts OSkin's textures back on the actor. Use it if your mod changed their textures
Function ReapplySkin(Actor a_actor) Global Native

; The names of all packs and mixes, including packs that only have parts like teeth, ears or genitals
String[] Function GetSkinNames() Global Native

; The skins the menu offers this actor, the ones that fit their sex and body, in the menu's order
String[] Function GetSkinsFor(Actor a_actor) Global Native

; The names of all packs
String[] Function GetPackNames() Global Native

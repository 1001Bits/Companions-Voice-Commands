Scriptname VoiceCompanionBridge extends Quest Hidden
{Bridge for the Companion Voice Commands F4SE plugin. The plugin can't pass an
 Actor object into Papyrus on VR (the VM's CreateObject crashes when called from
 an F4SE task), so it calls these global functions with just the int FormID. We
 resolve the actor natively here — inside Papyrus, where SetCompanion/
 DismissCompanion work — and run the real vanilla recruit/dismiss (which UCF
 hooks for full multi-companion + affinity).}

Function Recruit(int aiFormID) global
	Actor a = Game.GetForm(aiFormID) as Actor
	FollowersScript fs = Game.GetFormFromFile(0x000289E4, "Fallout4.esm") as FollowersScript
	if a && fs
		; Dogmeat (and any non-CompanionActorScript companion) is NOT handled by
		; SetCompanion — it casts the actor to companionactorscript and no-ops with
		; "None object" errors. Dogmeat has dedicated SetDogmeatCompanion/Dismiss-
		; DogmeatCompanion paths. Branch on the cast.
		if (a as companionactorscript)
			fs.SetCompanion(a, true, true, false)
			Debug.Trace("VoiceCompanionBridge: recruited " + a)
		else
			fs.SetDogmeatCompanion(a)
			Debug.Trace("VoiceCompanionBridge: recruited (dogmeat path) " + a)
		endif
	else
		Debug.Trace("VoiceCompanionBridge: Recruit failed to resolve actor/quest for " + aiFormID)
	endif
EndFunction

; Dogmeat has no dialogue — he "speaks" via bark idle animations. Play a playful
; bark as his acknowledgement for any command / when called. We resolve the actor
; from the FormID the plugin passes (NOT DogmeatIdles.BarkPlayful(), which goes
; through Game.GetCommonProperties().DogmeatCompanion.GetActorReference() — that
; alias is empty whenever Dogmeat isn't the *active* DogmeatCompanion, so the bark
; silently no-ops). Playing the idle directly on the actor always sounds.
Function BarkDogmeat(int aiFormID) global
	Actor a = Game.GetForm(aiFormID) as Actor
	DogmeatIdles di = Game.GetFormFromFile(0x000289E4, "Fallout4.esm") as DogmeatIdles
	if a && di
		a.PlayIdle(di.Dogmeat_Bark_Playful)
		Debug.Trace("VoiceCompanionBridge: dogmeat bark (direct) on " + a)
	else
		Debug.Trace("VoiceCompanionBridge: dogmeat bark FAILED resolve a=" + a + " di=" + di + " id=" + aiFormID)
	endif
EndFunction

; "Go there" — send the companion to walk where the player is pointing, WITHOUT
; needing a reference under the crosshair. We do it entirely in Papyrus (works on
; every runtime, no engine offsets): move our bundled persistent XMarker to a spot
; in front of the player (MoveTo offsets are in the target's LOCAL space, so
; +Y = straight ahead of the player's facing — and MoveTo safely handles any
; cell/worldspace transition), then PathToReference the companion to it. The
; C++ side just calls this with the companion's FormID.
Function GoThere(int aiCompanionID) global
	; Move our bundled persistent XMarker to where the player is pointing. On
	; flatscreen, prefer Game.GetCurrentCrosshairRef() — that's the actual
	; reference under the crosshair (object, NPC, container, door, etc.), so
	; "go there" sends the companion to exactly what you're looking at. If the
	; crosshair is on bare terrain (no pickable ref), fall back to projecting a
	; point ~1500u ahead of the player's facing (yaw-based world offset). The
	; C++ side walks the companion to the marker after a short delay.
	Actor player = Game.GetPlayer()
	ObjectReference marker = Game.GetFormFromFile(0x000801, "CompanionVoiceCommands.esp") as ObjectReference
	if !player || !marker
		Debug.Trace("VoiceCompanionBridge: GoThere failed resolve player=" + player + " marker=" + marker + " (esp loaded?)")
		return
	endif
	; Flat-screen crosshair pick isn't exposed in vanilla FO4 Papyrus, so we
	; intersect the crosshair RAY with the FLOOR plane at the player's feet,
	; instead of a fixed 1500u projection (which overshot / landed off-navmesh
	; when pointing at near ground). Ray origin = the eyes (~120u above feet),
	; direction from yaw+pitch. Where it crosses z = feet level:
	;     horizontal distance = eyeHeight / tan(pitch)
	; FO4 convention: GetAngleX/Z return DEGREES, +pitch = looking DOWN, and
	; Math.Sin/Cos/Tan take degrees. The C++ side walks the companion to the
	; marker after a short delay.
	float pitch = player.GetAngleX()
	float yaw   = player.GetAngleZ()
	float eyeHeight = 120.0
	if pitch > 5.0
		; Looking down — land the marker where the aim ray meets the floor.
		float horiz = eyeHeight / Math.Tan(pitch)
		if horiz > 4000.0   ; clamp so a near-flat aim doesn't fling it to the horizon
			horiz = 4000.0
		endif
		float dx = Math.Sin(yaw) * horiz
		float dy = Math.Cos(yaw) * horiz
		marker.MoveTo(player, dx, dy, 0.0)   ; dz 0 = player feet (floor) level
		Debug.Trace("VoiceCompanionBridge: GoThere -> floor hit (yaw=" + yaw + " pitch=" + pitch + " horiz=" + horiz + ")")
	else
		; Looking flat/up — no floor ahead; fall back to a fixed forward projection.
		float d    = 1500.0
		float cosP = Math.Cos(pitch)
		float dx = Math.Sin(yaw) * cosP * d
		float dy = Math.Cos(yaw) * cosP * d
		float dz = -1.0 * Math.Sin(pitch) * d
		marker.MoveTo(player, dx, dy, dz)
		Debug.Trace("VoiceCompanionBridge: GoThere -> forward proj fallback (yaw=" + yaw + " pitch=" + pitch + ")")
	endif
EndFunction

Function Dismiss(int aiFormID) global
	Actor a = Game.GetForm(aiFormID) as Actor
	FollowersScript fs = Game.GetFormFromFile(0x000289E4, "Fallout4.esm") as FollowersScript
	if a && fs
		if (a as companionactorscript)
			fs.DismissCompanion(a, true, false)
			Debug.Trace("VoiceCompanionBridge: dismissed " + a)
		else
			fs.DismissDogmeatCompanion(true, false)
			Debug.Trace("VoiceCompanionBridge: dismissed (dogmeat path) " + a)
		endif
	else
		Debug.Trace("VoiceCompanionBridge: Dismiss failed to resolve actor/quest for " + aiFormID)
	endif
EndFunction

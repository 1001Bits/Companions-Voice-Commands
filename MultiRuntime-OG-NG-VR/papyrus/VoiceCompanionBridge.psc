Scriptname VoiceCompanionBridge extends Quest Hidden
{Bridge for the Companion Voice Commands F4SE plugin. The plugin can't pass an
 Actor object into Papyrus on VR (the VM's CreateObject crashes when called from
 an F4SE task), so it calls these global functions with just the int FormID. We
 resolve the actor natively here — inside Papyrus, where SetCompanion/
 DismissCompanion work — and run the real vanilla recruit/dismiss (which UCF
 hooks for full multi-companion + affinity).

 Recruit() is reached only for a companion who is loaded and within call earshot
 of the player (checked C++-side in DoFollow), so a name misheard from ambient
 audio cannot enlist a story-locked companion from across the map.}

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
; in front of the player, then the C++ side walks the companion to it.
Function GoThere(int aiCompanionID) global
	Actor player = Game.GetPlayer()
	ObjectReference marker = Game.GetFormFromFile(0x000801, "CompanionVoiceCommands.esp") as ObjectReference
	if !player || !marker
		Debug.Trace("VoiceCompanionBridge: GoThere failed resolve player=" + player + " marker=" + marker + " (esp loaded?)")
		return
	endif
	; Flat-screen crosshair pick isn't exposed in vanilla FO4 Papyrus, so we
	; intersect the crosshair RAY with the FLOOR plane at the player's feet. Ray
	; origin = the eyes (~120u above feet), direction from yaw+pitch; where it
	; crosses z = feet level the horizontal distance is eyeHeight / tan(pitch).
	;
	; That expression diverges as the aim approaches level, so the result is
	; CLAMPED to [kMinHoriz, kMaxHoriz] and a level-or-upward aim simply takes
	; kMaxHoriz. Clamping instead of branching keeps the distance continuous
	; through level aim. The old code had a cliff at 5 degrees, below which it
	; always threw a fixed 1500u regardless of where you were looking — so a
	; natural "go over there" (which is usually only a degree or two down)
	; overshot every time. Its guard against that case tested horiz > 4000, but
	; the branch it sat in caps out near 1371, so the clamp never once fired.
	;
	; The marker always lands at FEET level (dz = 0). It is a walk destination:
	; projecting it along an upward ray only ever produced an unreachable point
	; in mid-air, which left the companion pathing at it indefinitely.
	;
	; FO4 convention: GetAngleX/Z return DEGREES, +pitch = looking DOWN, and
	; Math.Sin/Cos/Tan take degrees.
	float pitch = player.GetAngleX()
	float yaw   = player.GetAngleZ()
	float eyeHeight = 120.0
	float kMinHoriz = 150.0    ; don't drop the marker on the player's own feet
	float kMaxHoriz = 1500.0   ; furthest a single "go there" may throw it

	float horiz = kMaxHoriz
	if pitch > 0.5             ; any real downward aim -> true floor intersection
		horiz = eyeHeight / Math.Tan(pitch)
	endif
	if horiz > kMaxHoriz
		horiz = kMaxHoriz
	elseif horiz < kMinHoriz
		horiz = kMinHoriz
	endif

	float dx = Math.Sin(yaw) * horiz
	float dy = Math.Cos(yaw) * horiz
	marker.MoveTo(player, dx, dy, 0.0)
	Debug.Trace("VoiceCompanionBridge: GoThere -> floor point (yaw=" + yaw + " pitch=" + pitch + " horiz=" + horiz + ")")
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

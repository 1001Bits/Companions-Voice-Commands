"""Voice command phrases routed to the F4SE plugin as "CMD <name>" events.

Distinct from companion names (companions.py) — these are imperatives. Aliases
follow the same syntax as companion aliases: literal phrases or `re:` regex
fragments. The matcher imports these alongside companion names but tags the
fire as a command vs. a name, so the sender picks the right wire prefix.
"""

COMMANDS: dict[str, list[str]] = {
    # Player → companion: give me your junk
    # Broad regex: "take" anywhere before junk/stuff/things/crap/all, so
    # "take all my stuff", "take my junk", "take all of these", "take this/that"
    # all match.
    "TakeJunk":   ["take my junk", "take my stuff", "take all my stuff",
                   "take all my junk", "take all of these", "take all of this",
                   "take this", "take that", "take everything",
                   r"re:take\b.*\b(?:junk|stuff|things?|crap|all|everything|this|that|these)\b",
                   # Vosk mishears "take my junk/stuff" as "the/think/i think/tick/
                   # tape my junk" — accept those leading words before "my junk/stuff".
                   r"re:\b(?:the|think|tick|tank|tape|takes|day|to)\s+my\s+(?:junk|stuff|things?|crap)\b"],
    # Companion → player: hand over your inventory (minus equipped)
    "GiveAll":    ["give me all your stuff", "give me your stuff",
                   "give me everything", "give me all", "give",
                   r"re:give\s+me(?:\s+all)?(?:\s+(?:your|of\s+your))?\s*(?:stuff|things|everything|gear)?"],
    # Stop and wait at current position (engine command kStay).
    "Wait":       ["wait", "wait here", "wait there", "stay", "stay here",
                   "stay put", "hold position", "hold on", "stop",
                   r"re:(?:wait|stay)(?:\s+(?:here|there|put))?"],
    # Smart follow: if the companion isn't recruited yet, recruit them (vanilla
    # FollowersScript.SetCompanion — the menu's "Let's travel together"); if they
    # already follow, resume command-mode following. "join me"/"go with me" are
    # explicit recruit phrasings.
    "Follow":     ["follow", "follow me", "come with me", "come on",
                   "with me", "on me", "let's go", "lets go", "keep up",
                   "join me", "join up", "go with me", "come along",
                   # NOTE: bare "come" still means Follow, but "come here" must NOT
                   # (it's a GoThere point command) — negative lookahead drops
                   # "come (over/right) here". "come with me/on/along" still match.
                   r"re:(?:follow(?:\s+me)?|come(?!\s+(?:over\s+|right\s+)?here)(?:\s+(?:with\s+me|on|along))?|join(?:\s+(?:me|up))?|go\s+with\s+me)"],
    # Companion takes a few steps away from their current spot to unblock the
    # player — direction doesn't matter, just relocate off the player's path.
    "MoveAside":  ["move out of the way", "move out the way",
                   "move aside", "out of the way", "get out of the way",
                   "step aside", "excuse me", "move it",
                   # bare "move" still nudges aside, but "move there"/"move here"
                   # must NOT (those are GoThere point commands) — lookahead drops
                   # "move (over/right) there|here".
                   r"re:move(?!\s+(?:over\s+|right\s+)?(?:there|here))(?:\s+(?:out|aside|it))?"],
    # Heal removed 2026-06-02 (not working in-game). The plugin's kHeal handler is
    # now unreachable dead code — left in the DLL, harmless; strip on a later build.
    # Favor: walk to the nearest terminal and activate it (kInspect). Companions
    # can't run the hacking minigame, so "hack" = "go use that terminal".
    "HackTerminal": ["hack", "hack it", "hack the terminal", "hack terminal",
                     "hack this", "hack that",
                     r"re:hack(?:\s+(?:it|this|that|the\s+terminal|terminal))?"],
    # Favor: walk to the nearest door and open it (kInspect).
    "OpenDoor":   ["open", "open it", "open the door", "open door",
                   "open this", "open that", "get the door",
                   r"re:open(?:\s+(?:it|this|that|the\s+door|door))?"],

    # Send the companion to walk to wherever the player is pointing/aiming —
    # the reference under the VR primary wand (or flatscreen crosshair). Phrased
    # around "there"/"over there" so it never collides with "move" (MoveAside),
    # bare "go" (Follow), or "go home" (GoHome).
    "GoThere":    ["go there", "go over there", "over there", "head over there",
                   "right there", "go right there", "walk over there",
                   "stand over there", "get over there", "go to that spot",
                   # Vosk (esp. French-accented) mishears "there" as "three" /
                   # "their" / "they're". Critically, bare "three" is also a Curie
                   # name-alias (companions.py), so WITHOUT these the utterance
                   # matches no command and fires the name-CALL (= come-here /
                   # travel-to-player) instead of GoThere. Covering the
                   # "<motion> ... three" shapes lets GoThere win and suppress the
                   # name-CALL (matcher suppresses CALLs when any CMD matches).
                   "go three", "go over three", "head over three", "over three",
                   "go to three", "right three", "go their", "go they're",
                   # "come here" / "move there" are POINT commands (go to where the
                   # wand aims) — NOT come-to-player (only the companion NAME does
                   # that), NOT Follow, NOT MoveAside. Also "over/right here".
                   "come here", "come over here", "come right here", "over here", "right here",
                   "move there", "move over there", "move right there", "move here",
                   r"re:(?:go|head|walk|run|get|stand|move|come)\s+(?:over\s+|right\s+|to\s+)?(?:there|three|their|they'?re|here)",
                   r"re:over\s+(?:there|three|here)"],

    # Open the companion's dialogue / topics menu (like "Let's talk" in the
    # companion command wheel).
    "LetsTalk":   ["let's talk", "lets talk", "talk", "talk to me", "talk to you",
                   "let's chat", "lets chat", "let's speak", "i want to talk",
                   "open dialogue", "open dialog",
                   r"re:(?:let'?s\s+)?(?:talk|chat|speak)(?:\s+to\s+(?:me|you))?"],

    # Open the two-way companion trade menu (container exchange) — like "Let's
    # trade some equipment" in the companion wheel. Distinct from TakeJunk/
    # GiveAll, which are one-shot bulk transfers with no menu.
    "Trade":      ["let's trade", "lets trade", "trade", "trade equipment",
                   "let's trade equipment", "let's swap", "open trade",
                   "swap gear", "exchange items", "i want to trade",
                   r"re:(?:let'?s\s+)?(?:trade|swap)(?:\s+(?:equipment|gear|items))?"],

    # Dismiss the companion the vanilla way (FollowersScript.DismissCompanion) —
    # sends them to their home/settlement, same as the dialogue "Time to part
    # ways". (Recruit is handled by "Follow" above: saying follow to a
    # not-yet-recruited companion recruits them via SetCompanion.)
    "GoHome":     ["go home", "head home", "dismiss", "you're dismissed",
                   "you are dismissed", "part ways", "time to part ways",
                   "send you home", "go back home", "leave me",
                   # "go away" is a natural dismiss phrase; Vosk also commonly
                   # mishears "go home" as "go on home"/"the home"/"go on".
                   "go away", "away", "get home", "go on home", "the home",
                   r"re:(?:go|head)\s+(?:back\s+)?home",
                   r"re:go\s+away",
                   r"re:(?:part\s+ways|dismiss(?:ed)?)"],
}

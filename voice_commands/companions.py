"""Companion name -> recognized aliases (lowercased Vosk transcripts).

Vosk's small English model has a fixed vocabulary; proper-noun companion names
often get transcribed as split or near-homophone words. Aliases below are the
forms we expect Vosk to actually produce.

The player does not speak during normal play, so false-fires on common English
words are not a concern — accuracy of the bare name is the only goal. Add new
mishearings as you observe them when running with --debug.

Covers all 16 vanilla + DLC companions:
  Base game: Codsworth, Dogmeat, Piper, Nick, Preston, Cait, Curie, MacCready,
             Hancock, Strong, Deacon, Danse, X6-88
  Automatron: Ada
  Far Harbor: Old Longfellow
  Nuka-World: Porter Gage
"""

COMPANIONS: dict[str, list[str]] = {
    # ── "command my current follower" ─────────────────────────────────────────
    # Not a real NPC. The plugin resolves this sentinel to whoever is following you
    # right now (nearest loaded actor in CurrentCompanionFaction), so you can command
    # robot-workbench AUTOMATONS you built and any follower not listed by name —
    # "robot, come here", "companion, take my stuff", etc.
    "Companion":  ["companion", "robot", "follower", "automaton", "auto mat on",
                   "my robot", "my companion", "my follower", "the robot"],
    # Vosk has no entry for "Codsworth"; transcriptions are wildly variable
    # but always "god('s)? + <some short word>". One regex catches all observed
    # forms (god sort, god it, god sword(s), god('s) word(s), god('s) work).
    "Codsworth":  ["codsworth", "cods worth", "cogs worth", "cogsworth",
                   "cards worth",
                   r"re:god'?s?\s+(?:words?|swords?|sort|work|worth|it)"],
    # Vosk's small model has no "dogmeat" entry; transcripts shift between
    # don't|dog|don|what|made + meat|meet|read. Regex catches the whole family.
    "Dogmeat":    ["dogmeat", "dog meat",
                   r"re:(?:don'?t|dog|don|what|made)\s*(?:meat|meet|read)",
                   r"re:(?:what|he\s+taught)\s*me(?:at|eat)?"],
    "Piper":      ["piper", "pipa", "pipper", "fiber"],
    "Nick":       ["nick", "nic", "nick valentine", "valentine"],
    "Preston":    ["preston", "preston garvey", "pressed on", "presto",
                   "breasted"],
    # Vosk frequently transcribes "Cait" as a one-syllable Anglo word —
    # 'kate' / 'gate' are the most common, with 'gates' / 'kates' (plural-s)
    # firing when a partial-then-final transition adds the trailing s.
    "Cait":       ["cait", "kate", "cate", "kait", "get", "gate", "gates",
                   "kates", "cates", "kaitlyn", "katy"],
    # Vosk small EN has no "Curie" entry; it breaks the name into short syllables.
    # TRIMMED 2026-06-02: the greedy common-word aliases (good/goody/great/really/
    # green/kelly/julie/glee/could he/could be/gary/harry/career/courier/greed/cory/
    # carry/cure[bare], plus the catch-all regex) were removed — they false-fired on
    # game dialogue picked up through the speakers (an NPC line from Strong summoned
    # Curie while the player said nothing). Kept only DISTINCTIVE koo-REE / KER-ee
    # transcriptions that are very unlikely to occur in normal FO4 speech.
    "Curie":      ["curie", "curry", "cure ee", "cure he",
                   "kerry", "korea", "korean",
                   "queer ee", "queery", "cooney",
                   # re-added 2026-06-04 (Curie-soundalikes that aren't ultra-common
                   # words). Still OMITTING the hijackers: good/great/really/green/
                   # glee/greed/three/could-he/could-be + other names gary/harry/kelly/julie.
                   "cory", "carry", "currie", "cure"],
    "MacCready":  ["maccready", "mac cready", "mccready", "mick ready",
                   "mack ready", "mac ready", "make ready", "make", "mcgrady",
                   "granny"],
    "Hancock":    ["hancock", "han cock", "hand cock", "ham cock", "hang on"],
    "Strong":     ["strong"],
    "Deacon":     ["deacon", "deakin", "deeken", "digging", "diggin"],
    "Danse":      ["danse", "dance", "dans", "paladin danse", "does", "nice",
                   "dawn's", "don's"],
    "X6-88":      ["x six", "x six eighty eight", "x six eight eight",
                   "ex six", "x sixty eight", "a six", "a six eighty eight",
                   "hague six", "hague six eighty eight",
                   "it's six", "it's six eighty eight", "six eighty eight"],
    "Ada":        ["ada", "aida", "eight a", "hada", "data", "atta"],
    "Longfellow": ["longfellow", "long fellow", "old longfellow"],
    "Gage":       ["gage", "gauge", "page", "porter gage"],

    # ── Custom companion mods (recognition only until their ref FormIDs are
    #    wired in CompanionCall.cpp — needs the mods installed). ──────────────
    "Heather":    ["heather", "heath her", "heath", "feather", "heater",
                   "hither", "heather casdin", "casdin"],
    "Ivy":        ["ivy", "ivey", "ivi", "i v", "ivory", "avi", "ifi"],
    "Ellen":      ["ellen", "allen", "alan", "ellyn", "elin", "helen",
                   "ellen the cartographer", "cartographer"],
    "Darlene":    ["darlene", "darleen", "darling", "darlin", "marlene",
                   "dar lene"],
    "Audrey":     ["audrey", "audrie", "audra", "all dry", "odd ray",
                   "oddrey", "ardry", "odery"],
    "Molly":      ["molly", "mollie", "moly", "mali", "mommy", "mauley",
                   "mollee", "wally"],
    # baked in 2026-06-04 (were in a user's custom_companions.json)
    "Nora":       ["nora", "norah", "nor a", "laura", "nora spouse"],
    "Kate":       ["kate", "kat", "cate", "kaye"],   # NB collides with Cait by design
    "Blood Rose": ["blood rose", "bloodrose", "blood rows", "rose"],  # "rose" also = Settler Rose (intended)
    "Daniel":     ["daniel", "danielle", "dan yell", "dani", "danio"],

    # ── Settlers of the Commonwealth (3DNPC_FO4Settler.esp) ─────────────────
    "Akira":      ["akira", "akeera", "a kira", "kira"],
    "Blake":      ["blake", "black", "blaek", "blade"],
    "Bob":        ["bob", "bobb", "bub"],
    "Bogaerts":   ["bogaerts", "bogart", "bogarts", "bo gart", "boggart"],
    "Clayton":    ["clayton", "clay ton", "claydon", "clinton"],
    "Clover":     ["clover", "clove her", "clover", "glover"],
    "Courtney":   ["courtney", "court knee", "cortney", "courtnay"],
    "Doc":        ["doc", "dock", "doctor", "docks"],
    "Dyson":      ["dyson", "dison", "dyce on", "dison", "dyceon"],
    "Emmon":      ["emmon", "eamon", "amon", "eman", "lemon", "common"],
    "Evan":       ["evan", "evon", "heaven", "even", "kevin"],
    "Faye":       ["faye", "fay", "fae", "fey"],
    "Genevieve":  ["genevieve", "jenny eve", "jen of eve", "geneva", "jennifer"],
    "Ginny":      ["ginny", "jenny", "ginnie", "guinea", "jinni"],
    "Grease":     ["grease", "greece", "greased", "grease"],
    "Hoss":       ["hoss", "haas", "hos", "horse", "boss"],
    "Jay":        ["jay", "j", "jay thirty", "jokebot", "robot", "j three three"],
    "Javier":     ["javier", "harvey eh", "hobby air", "javi", "xavier"],
    "Kim":        ["kim", "kym", "kim", "king"],
    "Luke":       ["luke", "look", "luc", "duke"],
    "Morgan":     ["morgan", "morgen", "moregan", "organ"],
    "Peter":      ["peter", "pita", "peater", "peter"],
    "Phineas":    ["phineas", "phinneas", "fin e us", "finance", "phineus"],
    "Pumpkin":    ["pumpkin", "pump kin", "punkin", "pumkin"],
    "Pyke":       ["pyke", "pike", "pyke", "peik"],
    "Rose":       ["rose", "rows", "roes", "rosa"],
    "Seven":      ["seven", "sevin", "heaven", "sefen"],
    "Terrance":   ["terrance", "terrence", "terence", "tarrance", "terms"],
    "Tonya":      ["tonya", "tanya", "tonia", "tin can tonya", "sonya"],
    "Vicky":      ["vicky", "vicki", "vickie", "ricky", "wiki"],
    "Zhane":      ["zhane", "zane", "shane", "jane", "zain"],
    # Alphanumeric designation — Vosk renders the digits as words. Cover the
    # spoken forms ("r four oh four", "are four oh four") and clipped variants.
    "R4-04":      ["r four oh four", "are four oh four", "r four o four",
                   "are four o four", "r four zero four", "r four", "are four",
                   "arf or four", "our four oh four", "r404",
                   r"re:(?:r|are|our)\s*four\s*(?:oh|o|zero)?\s*four"],
}

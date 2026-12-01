# Black Ops III player stats (mp_stats.ddl)

Schema of the multiplayer stats DDL, read out of the running game.

| | |
|---|---|
| asset | `gamedata/ddl/mp/mp_stats.ddl` |
| DDL version | 178 |
| checksum | `0xf8e3b339` |
| root size | 883384 bits (110423 bytes) |
| structs | 38 |
| enums | 13 |

## How this was obtained

The shipped `BlackOps3.exe` is Arxan-packed: on disk `.text` and `.rdata`
have an entropy of ~7.9 and contain no game strings at all, so none of this
is visible statically. The tooling in `tools/stats` (gitignored, local only)
dumps the decrypted image and the zone allocation out of the live process,
finds the loaded DDL asset by name, and walks its struct, member and enum
tables.

The stat indices come from the fastfiles, so this describes the *installed*
build. Regenerate after a game update and compare the checksum.

## Where a stat lives

```
mp_stats.ddl (root)
  playerstatslist[763]          <- index = StatKey (globalstats_e)
    intstat_s
      statvalue                uint32   <- what LiveStats_SetStatByKey writes
      arenavalue               uint32
      challengevalue           uint16
```

Keys of interest:

| key | index |
|---|---:|
| `rank` | 641 |
| `rankxp` | 642 |
| `plevel` | 637 |
| `hasprestiged` | 129 |
| `paragon_rank` | 611 |
| `paragon_rankxp` | 612 |
| `paragon_icon_id` | 608 |
| `codpoints` | 45 |
| `all_diamond_weapons` | 3 |
| `challenges` | 41 |
| `arena_max_rank` | 14 |

The full list is generated into `src/StatsKeys.h` as `enum class StatKey`.

## Unlock state

Progression unlocks are *not* in `playerstatslist`; they live in their own
root members:

| path | shape | what it does |
|---|---|---|
| `itemstats[256]/purchased` | 1 bit | item (weapon/perk/...) is owned |
| `itemstats[256]/xp` | 24 bits | weapon XP, max 16777215 |
| `itemstats[256]/plevel` | 4 bits | weapon level, max 15 - gates attachments and camos |
| `itemstats[256]/isproversionunlocked[3]` | 1 bit | pro version of the item |
| `itemstats[256]/stats[20]` | `intstat_s` | per-item counters, indexed by `weaponstat_e` |
| `attachments[43]/stats[20]` | `intstat_s` | per-attachment counters (`attachments_e`) |
| `variantstats[251]/stats[8]` | uint32 | per-variant counters (`variantstattype_e`) |
| `specialiststats[12]/stats[12]` | `intstat_s` | specialist counters (`specialiststattype_e`) |
| `unlocks[32]` | bytes | unlock bitfield |
| `musicunlocks[32]` | 1 bit | music tracks |
| `unlocktokencount_weapon` | int32 | spare weapon unlock tokens |
| `unlocktokencount_attachment` | int32 | spare attachment unlock tokens |
| `prestigetokens[20]` | `prestigetokens_s` | permanent-unlock tokens (`prestigetokentype_e`) |
| `emblemstats/icons[1024]`, `/backgrounds[800]` | `emblemicon_s` | emblem parts |

## Root members

```
  0 playerxuid                         uint64       64 bits  off=94984   
  1 securexuid                         uint64       64 bits  off=1984    
  2 playerstatslist[763]               struct    61040 bits  off=696664   -> struct #1
  3 higheststats[8]                    uint         24 bits  off=70488    max=16777215
  4 hashlen                            uint         32 bits  off=681288   max=4294967295
  5 statshash[50]                      byte          8 bits  off=880      max=255
  6 recentearnings[10]                 struct      960 bits  off=695704   -> struct #2
  7 recenthitloccounts[10]             struct      400 bits  off=1584     -> struct #3
  8 recentscores[10]                   struct      800 bits  off=69688    -> struct #4
  9 afteractionreportstats             struct    13736 bits  off=681576   -> struct #5
 10 currenthitlocationindex            uint          4 bits  off=826888   max=10
 11 gamehistory[2]                     struct    12368 bits  off=668664   -> struct #9
 12 probation[2]                       struct      192 bits  off=862096   -> struct #10
 13 playerstatsbygametype[26]          struct    87568 bits  off=150984   -> struct #11
 14 weaponacvstats[128]                struct    44032 bits  off=95048    -> struct #14
 15 itemstats[256]                     struct   430080 bits  off=238584   -> struct #15
 16 groupstats[22]                     struct    35200 bits  off=826896   -> struct #12
 17 unlocks[32]                        byte          8 bits  off=695344   max=255
 18 attachments[43]                    struct    68800 bits  off=758088   -> struct #16
 19 variantstats[251]                  struct    64256 bits  off=5424     -> struct #17
 20 specialiststats[12]                struct    11616 bits  off=139272   -> struct #18
 21 tenthspecialistcontract            struct       40 bits  off=2048     -> struct #19
 22 blackjack_contract_count           uint         16 bits  off=94904    max=65535
 23 blackjack_purchase_count           uint         32 bits  off=78224    max=4294967295
 24 consumables[8]                     struct      512 bits  off=3088     -> struct #20
 25 contracts[10]                      struct      960 bits  off=2096     -> struct #21
 26 contractsaar[10]                   struct      960 bits  off=93944    -> struct #21
 27 ui_seen_contracts_menu             uint          1 bits  off=883278   max=1
 28 ui_seen_side_bet_congrats          uint          1 bits  off=883273   max=1
 29 ui_seen_weekly_congrats            uint          1 bits  off=883280   max=1
 30 ui_seen_daily_congrats             uint          1 bits  off=883379   max=1
 31 ui_last_weapon_drop_vo_timestamp   uint         32 bits  off=695600   max=4294967295
 32 ui_seen_new_contracts              uint          1 bits  off=883345   max=1
 33 ui_seen_community_contract         uint          1 bits  off=883275   max=1
 34 ui_community_contract_milestone    uint          3 bits  off=70744    max=4
 35 mp_loot_xp_due                     int          32 bits  off=883216   max=2147483647
 36 weaponstats[100]                   struct    20000 bits  off=862288   -> struct #22
 37 skill_rating                       float        32 bits  off=681032  
 38 skill_variance                     float        32 bits  off=695672  
 39 gt_skill_rating[26]                float        32 bits  off=882384  
 40 gt_skill_variance[26]              float        32 bits  off=78336   
 41 onboardingstate                    uint          3 bits  off=695664   max=4
 42 onboardinggamesplayed              uint         32 bits  off=70680    max=4294967295
 43 emblemstats                        struct    14744 bits  off=79168    -> struct #25
 44 clantagstats                       struct      160 bits  off=757896   -> struct #27
 45 lastconsolesave                    uint          4 bits  off=4080     max=9
 46 consoleinfo[10]                    struct     4480 bits  off=73744    -> struct #29
 47 connectionid                       uint64       64 bits  off=94920   
 48 uploadbandwidth                    uint         32 bits  off=238552   max=4294967295
 49 demonwareflags[32]                 byte          8 bits  off=70752    max=255
 50 statresetnotification              uint64       64 bits  off=681064  
 51 arenastats[9]                      struct     2736 bits  off=71008    -> struct #30
 52 arenaperseasonstats                struct      304 bits  off=0        -> struct #30
 53 arenabest                          struct      304 bits  off=4096     -> struct #30
 54 arenabestplaylist                  string      256 bits  off=681320  
 55 arenachallengeseasons[12]          ushort       16 bits  off=757704   max=65535
 56 bestleague                         struct        8 bits  off=69680    -> struct #31
 57 gamebookmarks[16]                  uint64       64 bits  off=4400    
 58 gamebookmarkindex                  uint          5 bits  off=2088     max=16
 59 sessionrejointimestamp             uint         32 bits  off=848      max=4294967295
 60 sessionrejoinsessionsecid          uint64       64 bits  off=681224  
 61 prestigetokens[20]                 struct      320 bits  off=3760     -> struct #32
 62 motdversionviewed                  int          32 bits  off=93912    max=2147483647
 63 motdviewtime                       int          32 bits  off=70712    max=2147483647
 64 extmsgversionviewed_zm             int          32 bits  off=681192   max=2147483647
 65 extmsgversionviewed_mp             int          32 bits  off=681160   max=2147483647
 66 extmsgversionviewed_cp             int          32 bits  off=681128   max=2147483647
 67 extmsgversionviewed_ugc            int          32 bits  off=758056   max=2147483647
 68 extmsgversionviewed_loot           int          32 bits  off=3056     max=2147483647
 69 extmsgversionviewed_arena          int          32 bits  off=139080   max=2147483647
 70 unlocktokencount_weapon            int          32 bits  off=304      max=2147483647
 71 unlocktokencount_attachment        int          32 bits  off=695312   max=2147483647
 72 combattrainingwins                 int          32 bits  off=695632   max=2147483647
 73 doublexpgroups[64]                 uint          1 bits  off=883281   max=1
 74 dlc                                struct      160 bits  off=139112   -> struct #33
 75 behaviortracker                    struct       96 bits  off=150888   -> struct #34
 76 completedfirsttimeflow             uint          1 bits  off=883277   max=1
 77 musicunlocks[32]                   uint          1 bits  off=883347   max=1
 78 validationevent                    string       48 bits  off=1280    
 79 emblembreadcrumbs[2]               struct      256 bits  off=1328     -> struct #35
 80 blackmarketshowbreadcrumb          uint          1 bits  off=883279   max=1
 81 codpointmsgseen                    uint          1 bits  off=883346   max=1
 82 retailincentivemsgseen             uint          1 bits  off=883274   max=1
 83 digitalincentivemsgseen            uint          1 bits  off=883380   max=1
 84 spincentivemsgseen                 uint          1 bits  off=883276   max=1
 85 spincentiveexploitmsgseen          uint          1 bits  off=883272   max=1
 86 extrabools[24]                     uint          1 bits  off=883248   max=1
 87 extrabytes[20]                     byte          8 bits  off=3600     max=255
 88 playerpollvotes[32]                struct      512 bits  off=336      -> struct #36
 89 weaponcontractdata                 struct       96 bits  off=882288   -> struct #37
 90 lastseenthermometervalue           fixed         8 bits  off=4088     max=7
 91 periodicladderrarities[5]          ushort       16 bits  off=78256    max=65535
 92 __pad                              pad           3 bits  off=883381  
```

## Structs

### #0 `root` - 883384 bits, 93 members

```
playerxuid                         uint64       64 bits  off=94984   
securexuid                         uint64       64 bits  off=1984    
playerstatslist[763]               struct    61040 bits  off=696664   -> struct #1
higheststats[8]                    uint         24 bits  off=70488    max=16777215
hashlen                            uint         32 bits  off=681288   max=4294967295
statshash[50]                      byte          8 bits  off=880      max=255
recentearnings[10]                 struct      960 bits  off=695704   -> struct #2
recenthitloccounts[10]             struct      400 bits  off=1584     -> struct #3
recentscores[10]                   struct      800 bits  off=69688    -> struct #4
afteractionreportstats             struct    13736 bits  off=681576   -> struct #5
currenthitlocationindex            uint          4 bits  off=826888   max=10
gamehistory[2]                     struct    12368 bits  off=668664   -> struct #9
probation[2]                       struct      192 bits  off=862096   -> struct #10
playerstatsbygametype[26]          struct    87568 bits  off=150984   -> struct #11
weaponacvstats[128]                struct    44032 bits  off=95048    -> struct #14
itemstats[256]                     struct   430080 bits  off=238584   -> struct #15
groupstats[22]                     struct    35200 bits  off=826896   -> struct #12
unlocks[32]                        byte          8 bits  off=695344   max=255
attachments[43]                    struct    68800 bits  off=758088   -> struct #16
variantstats[251]                  struct    64256 bits  off=5424     -> struct #17
specialiststats[12]                struct    11616 bits  off=139272   -> struct #18
tenthspecialistcontract            struct       40 bits  off=2048     -> struct #19
blackjack_contract_count           uint         16 bits  off=94904    max=65535
blackjack_purchase_count           uint         32 bits  off=78224    max=4294967295
consumables[8]                     struct      512 bits  off=3088     -> struct #20
contracts[10]                      struct      960 bits  off=2096     -> struct #21
contractsaar[10]                   struct      960 bits  off=93944    -> struct #21
ui_seen_contracts_menu             uint          1 bits  off=883278   max=1
ui_seen_side_bet_congrats          uint          1 bits  off=883273   max=1
ui_seen_weekly_congrats            uint          1 bits  off=883280   max=1
ui_seen_daily_congrats             uint          1 bits  off=883379   max=1
ui_last_weapon_drop_vo_timestamp   uint         32 bits  off=695600   max=4294967295
ui_seen_new_contracts              uint          1 bits  off=883345   max=1
ui_seen_community_contract         uint          1 bits  off=883275   max=1
ui_community_contract_milestone    uint          3 bits  off=70744    max=4
mp_loot_xp_due                     int          32 bits  off=883216   max=2147483647
weaponstats[100]                   struct    20000 bits  off=862288   -> struct #22
skill_rating                       float        32 bits  off=681032  
skill_variance                     float        32 bits  off=695672  
gt_skill_rating[26]                float        32 bits  off=882384  
gt_skill_variance[26]              float        32 bits  off=78336   
onboardingstate                    uint          3 bits  off=695664   max=4
onboardinggamesplayed              uint         32 bits  off=70680    max=4294967295
emblemstats                        struct    14744 bits  off=79168    -> struct #25
clantagstats                       struct      160 bits  off=757896   -> struct #27
lastconsolesave                    uint          4 bits  off=4080     max=9
consoleinfo[10]                    struct     4480 bits  off=73744    -> struct #29
connectionid                       uint64       64 bits  off=94920   
uploadbandwidth                    uint         32 bits  off=238552   max=4294967295
demonwareflags[32]                 byte          8 bits  off=70752    max=255
statresetnotification              uint64       64 bits  off=681064  
arenastats[9]                      struct     2736 bits  off=71008    -> struct #30
arenaperseasonstats                struct      304 bits  off=0        -> struct #30
arenabest                          struct      304 bits  off=4096     -> struct #30
arenabestplaylist                  string      256 bits  off=681320  
arenachallengeseasons[12]          ushort       16 bits  off=757704   max=65535
bestleague                         struct        8 bits  off=69680    -> struct #31
gamebookmarks[16]                  uint64       64 bits  off=4400    
gamebookmarkindex                  uint          5 bits  off=2088     max=16
sessionrejointimestamp             uint         32 bits  off=848      max=4294967295
sessionrejoinsessionsecid          uint64       64 bits  off=681224  
prestigetokens[20]                 struct      320 bits  off=3760     -> struct #32
motdversionviewed                  int          32 bits  off=93912    max=2147483647
motdviewtime                       int          32 bits  off=70712    max=2147483647
extmsgversionviewed_zm             int          32 bits  off=681192   max=2147483647
extmsgversionviewed_mp             int          32 bits  off=681160   max=2147483647
extmsgversionviewed_cp             int          32 bits  off=681128   max=2147483647
extmsgversionviewed_ugc            int          32 bits  off=758056   max=2147483647
extmsgversionviewed_loot           int          32 bits  off=3056     max=2147483647
extmsgversionviewed_arena          int          32 bits  off=139080   max=2147483647
unlocktokencount_weapon            int          32 bits  off=304      max=2147483647
unlocktokencount_attachment        int          32 bits  off=695312   max=2147483647
combattrainingwins                 int          32 bits  off=695632   max=2147483647
doublexpgroups[64]                 uint          1 bits  off=883281   max=1
dlc                                struct      160 bits  off=139112   -> struct #33
behaviortracker                    struct       96 bits  off=150888   -> struct #34
completedfirsttimeflow             uint          1 bits  off=883277   max=1
musicunlocks[32]                   uint          1 bits  off=883347   max=1
validationevent                    string       48 bits  off=1280    
emblembreadcrumbs[2]               struct      256 bits  off=1328     -> struct #35
blackmarketshowbreadcrumb          uint          1 bits  off=883279   max=1
codpointmsgseen                    uint          1 bits  off=883346   max=1
retailincentivemsgseen             uint          1 bits  off=883274   max=1
digitalincentivemsgseen            uint          1 bits  off=883380   max=1
spincentivemsgseen                 uint          1 bits  off=883276   max=1
spincentiveexploitmsgseen          uint          1 bits  off=883272   max=1
extrabools[24]                     uint          1 bits  off=883248   max=1
extrabytes[20]                     byte          8 bits  off=3600     max=255
playerpollvotes[32]                struct      512 bits  off=336      -> struct #36
weaponcontractdata                 struct       96 bits  off=882288   -> struct #37
lastseenthermometervalue           fixed         8 bits  off=4088     max=7
periodicladderrarities[5]          ushort       16 bits  off=78256    max=65535
__pad                              pad           3 bits  off=883381  
```

### #1 `intstat_s` - 80 bits, 3 members

```
statvalue                          uint         32 bits  off=0        max=4294967295
arenavalue                         uint         32 bits  off=32       max=4294967295
challengevalue                     ushort       16 bits  off=64       max=65535
```

### #2 `prevscores_s` - 96 bits, 6 members

```
score                              uint         24 bits  off=64       max=16777215
timeplayed                         uint         32 bits  off=0        max=4294967295
kills                              uint         16 bits  off=48       max=65535
deaths                             uint         16 bits  off=32       max=65535
valid                              uint          1 bits  off=88       max=1
__pad                              pad           7 bits  off=89      
```

### #3 `prevhitlocationcounts_s` - 40 bits, 4 members

```
hitlocations[19]                   uint          1 bits  off=0        max=1
criticalhitlocations[19]           uint          1 bits  off=20       max=1
valid                              uint          1 bits  off=19       max=1
__pad                              pad           1 bits  off=39      
```

### #4 `prevscoreswithgametype_s` - 80 bits, 6 members

```
score                              uint         24 bits  off=48       max=16777215
kills                              ushort       16 bits  off=32       max=65535
deaths                             ushort       16 bits  off=16       max=65535
gametype                           ushort       16 bits  off=0        max=65535
valid                              uint          1 bits  off=72       max=1
__pad                              pad           7 bits  off=73      
```

### #5 `afteractionreportstats_s` - 13736 bits, 40 members

```
valid                              uint          1 bits  off=13735    max=1
privatematch                       uint          1 bits  off=13733    max=1
wagermatch                         uint          1 bits  off=13732    max=1
wagermatchfailed                   uint          1 bits  off=13734    max=1
hardcore                           uint          1 bits  off=13728    max=1
xpearned                           ushort       16 bits  off=472      max=65535
cpearned                           ushort       16 bits  off=13680    max=65535
cryptokeysbeforematch              ushort       16 bits  off=856      max=65535
lootxpbeforematch                  uint          9 bits  off=392      max=256
lootxpearned                       uint         32 bits  off=408      max=4294967295
matchbonus                         ushort       16 bits  off=488      max=65535
miscbonus                          ushort       16 bits  off=792      max=65535
gametype                           ushort       16 bits  off=440      max=65535
kills                              ushort       16 bits  off=824      max=65535
deaths                             ushort       16 bits  off=808      max=65535
bestkillstreak                     ushort       16 bits  off=872      max=65535
headshots                          ushort       16 bits  off=16       max=65535
score                              ushort       16 bits  off=840      max=65535
nemesisrank                        ushort       16 bits  off=1144     max=65535
nemesisrankicon                    ushort       16 bits  off=0        max=65535
nemesiskills                       ushort       16 bits  off=13520    max=65535
nemesiskilledby                    ushort       16 bits  off=13664    max=65535
nemesisname                        string      256 bits  off=888     
nemesisxuid                        uint64       64 bits  off=1160    
nemesisheroindex                   byte          8 bits  off=1240     max=255
bestweaponindex                    byte          8 bits  off=456      max=255
bestweaponaccuracy                 ushort       16 bits  off=120      max=65535
topweaponitemindex                 byte          8 bits  off=464      max=255
topweaponkills                     ushort       16 bits  off=1224     max=65535
wagerawards[3]                     uint          1 bits  off=13729    max=1
demofileid                         uint64       64 bits  off=56      
leagueteamid                       uint64       64 bits  off=13456   
lobbypopup                         string      128 bits  off=13536   
globalstats[763]                   ushort       16 bits  off=1248     max=65535
surveyid                           int          32 bits  off=504      max=2147483647
team                               uint          2 bits  off=13720    max=2
alliesscore                        uint         24 bits  off=32       max=16777215
axisscore                          uint         24 bits  off=13696    max=16777215
gametyperef                        string      256 bits  off=536     
mapname                            string      256 bits  off=136     
```

### #6 `gamemodecompletionhistory_s` - 144 bits, 6 members

```
started                            uint         24 bits  off=24       max=16777215
?                                  uint         24 bits  off=120      max=16777215
dashboard                          uint         24 bits  off=0        max=16777215
timeout                            uint         24 bits  off=48       max=16777215
kicked                             uint         24 bits  off=72       max=16777215
completed                          uint         24 bits  off=96       max=16777215
```

### #7 `gamemodehistorystats_s` - 288 bits, 2 members

```
played                             struct      144 bits  off=144      -> struct #6
hosted                             struct      144 bits  off=0        -> struct #6
```

### #8 `matchhistorystats_s` - 184 bits, 11 members

```
startingtime                       uint         32 bits  off=48       max=4294967295
endingtime                         uint         32 bits  off=8        max=4294967295
score                              uint         24 bits  off=120      max=16777215
scoreboardposition                 uint          5 bits  off=40       max=31
kills                              ushort       16 bits  off=104      max=65535
deaths                             ushort       16 bits  off=88       max=65535
teamscoreratio                     float        32 bits  off=144     
gametype                           uint          5 bits  off=0        max=31
quittype                           uint          3 bits  off=80       max=4
forgiven                           uint          1 bits  off=176      max=1
__pad                              pad           7 bits  off=177     
```

### #9 `gamehistorystats_s` - 6184 bits, 3 members

```
modehistory                        struct      288 bits  off=5896     -> struct #7
matchhistory[32]                   struct     5888 bits  off=8        -> struct #8
currentmatchhistoryindex           byte          8 bits  off=0        max=255
```

### #10 `probation_s` - 96 bits, 3 members

```
version                            uint         32 bits  off=64       max=4294967295
timewhenprobationisdone            uint         32 bits  off=0        max=4294967295
count                              uint         32 bits  off=32       max=4294967295
```

### #11 `gametypestats_s` - 3368 bits, 32 members

```
assists                            struct       80 bits  off=2808     -> struct #1
cur_win_streak                     struct       80 bits  off=2888     -> struct #1
crush                              struct       80 bits  off=1688     -> struct #1
deaths                             struct       80 bits  off=1368     -> struct #1
defends                            struct       80 bits  off=1528     -> struct #1
kdratio                            struct       80 bits  off=2648     -> struct #1
kills                              struct       80 bits  off=1768     -> struct #1
kill_streak                        struct       80 bits  off=968      -> struct #1
losses                             struct       80 bits  off=1608     -> struct #1
losses_late_join                   struct       80 bits  off=2728     -> struct #1
offends                            struct       80 bits  off=2968     -> struct #1
score                              struct       80 bits  off=1848     -> struct #1
ties                               struct       80 bits  off=3128     -> struct #1
time_played_total                  struct       80 bits  off=1048     -> struct #1
top3                               struct       80 bits  off=3208     -> struct #1
top3team                           struct       80 bits  off=1288     -> struct #1
topplayer                          struct       80 bits  off=1208     -> struct #1
wins                               struct       80 bits  off=3288     -> struct #1
win_streak                         struct       80 bits  off=1448     -> struct #1
wlratio                            struct       80 bits  off=1128     -> struct #1
challenge1                         struct       80 bits  off=1928     -> struct #1
challenge2                         struct       80 bits  off=2008     -> struct #1
challenge3                         struct       80 bits  off=2088     -> struct #1
challenge4                         struct       80 bits  off=2168     -> struct #1
challenge5                         struct       80 bits  off=2248     -> struct #1
challenge6                         struct       80 bits  off=2328     -> struct #1
challenge7                         struct       80 bits  off=2408     -> struct #1
challenge8                         struct       80 bits  off=2488     -> struct #1
challenge9                         struct       80 bits  off=2568     -> struct #1
challenge10                        struct       80 bits  off=3048     -> struct #1
prevscoreindex                     int           5 bits  off=960      max=10
prevscores[10]                     struct      960 bits  off=0        -> struct #2
```

### #12 `groupstats_s` - 1600 bits, 1 members

```
stats[20]                          struct     1600 bits  off=0        -> struct #1
```

### #13 `acvstat_s` - 8 bits, 2 members

```
acvmarkedold[5]                    uint          1 bits  off=0        max=1
__pad                              pad           3 bits  off=5       
```

### #14 `weaponacvstats_s` - 344 bits, 1 members

```
acvstats[43]                       struct      344 bits  off=0        -> struct #13
```

### #15 `itemstat_s` - 1680 bits, 7 members

```
purchased                          uint          1 bits  off=1632     max=1
markedold                          uint          1 bits  off=1679     max=1
isproversionunlocked[3]            uint          1 bits  off=1676     max=1
stats[20]                          struct     1600 bits  off=24       -> struct #1
attachmentmarkedold[43]            uint          1 bits  off=1633     max=1
xp                                 uint         24 bits  off=0        max=16777215
plevel                             uint          4 bits  off=1624     max=15
```

### #16 `attachmentstats_s` - 1600 bits, 1 members

```
stats[20]                          struct     1600 bits  off=0        -> struct #1
```

### #17 `variantstat_s` - 256 bits, 1 members

```
stats[8]                           uint         32 bits  off=0        max=4294967295
```

### #18 `specialiststat_s` - 968 bits, 3 members

```
stats[12]                          struct      960 bits  off=0        -> struct #1
transmissionisold[6]               uint          1 bits  off=960      max=1
__pad                              pad           2 bits  off=966     
```

### #19 `tenthspecialistcontract_s` - 40 bits, 6 members

```
active                             uint          1 bits  off=32       max=1
working_towards_special_card_number uint          3 bits  off=0        max=7
special_card_earned                uint          1 bits  off=33       max=1
remaining_time                     int          15 bits  off=8        max=16383
last_selected_specialist           uint          5 bits  off=24       max=16
__pad                              pad           6 bits  off=34      
```

### #20 `consumable_s` - 64 bits, 2 members

```
awarded                            uint         32 bits  off=32       max=4294967295
consumed                           uint         32 bits  off=0        max=4294967295
```

### #21 `contract_s` - 96 bits, 11 members

```
active                             uint          1 bits  off=93       max=1
award_given                        uint          1 bits  off=88       max=1
extra_flag_0                       uint          1 bits  off=89       max=1
extra_flag_1                       uint          1 bits  off=90       max=1
extra_flag_2                       uint          1 bits  off=91       max=1
extra_flag_3                       uint          1 bits  off=92       max=1
index                              uint         16 bits  off=48       max=65535
progress                           uint         24 bits  off=64       max=16777215
extra_uint24_0                     uint         24 bits  off=0        max=16777215
extra_uint24_1                     uint         24 bits  off=24       max=16777215
__pad                              pad           2 bits  off=94      
```

### #22 `weaponstat_s` - 200 bits, 2 members

```
optionmarkedasold[196]             uint          1 bits  off=0        max=1
__pad                              pad           4 bits  off=196     
```

### #23 `emblemicon_s` - 8 bits, 4 members

```
purchased                          uint          1 bits  off=1        max=1
markedold                          uint          1 bits  off=2        max=1
unlocked                           uint          1 bits  off=0        max=1
__pad                              pad           5 bits  off=3       
```

### #24 `emblemlayer_s` - 1 bits, 1 members

```
markedold                          uint          1 bits  off=0        max=1
```

### #25 `emblemstats_s` - 14744 bits, 6 members

```
layerspurchased                    uint          4 bits  off=8192     max=12
layers[12]                         struct       12 bits  off=14728    -> struct #24
icons[1024]                        struct     8192 bits  off=0        -> struct #23
backgrounds[800]                   struct     6400 bits  off=8200     -> struct #23
materials[128]                     struct      128 bits  off=14600    -> struct #24
__pad                              pad           4 bits  off=14740   
```

### #26 `clantagfeatures_s` - 8 bits, 3 members

```
purchased                          uint          1 bits  off=0        max=1
markedold                          uint          1 bits  off=1        max=1
__pad                              pad           6 bits  off=2       
```

### #27 `clantagstats_s` - 160 bits, 3 members

```
features[14]                       struct      112 bits  off=0        -> struct #26
selectedfeature                    byte          8 bits  off=152      max=255
clanname                           string       40 bits  off=112     
```

### #28 `ipaddress_s` - 32 bits, 4 members

```
a                                  byte          8 bits  off=0        max=255
b                                  byte          8 bits  off=8        max=255
c                                  byte          8 bits  off=16       max=255
d                                  byte          8 bits  off=24       max=255
```

### #29 `consoleinfo_s` - 448 bits, 6 members

```
consoleid64                        string      256 bits  off=64      
macaddress                         uint64       64 bits  off=0       
usecount                           uint         32 bits  off=320      max=4294967295
timestamp                          uint         32 bits  off=416      max=4294967295
ipexternal                         struct       32 bits  off=384      -> struct #28
nattype                            uint         32 bits  off=352      max=4294967295
```

### #30 `arenastats_s` - 304 bits, 10 members

```
season                             ushort       16 bits  off=128      max=65535
points                             uint         32 bits  off=96       max=4294967295
matchstartpoints                   uint         32 bits  off=208      max=4294967295
skill                              float        32 bits  off=64      
variance                           float        32 bits  off=0       
winstreak                          uint         32 bits  off=144      max=4294967295
wins                               uint         32 bits  off=272      max=4294967295
losses                             uint         32 bits  off=32       max=4294967295
losses_late_join                   uint         32 bits  off=176      max=4294967295
ties                               uint         32 bits  off=240      max=4294967295
```

### #31 `leaguestats_s` - 8 bits, 7 members

```
leagueid                           uint          1 bits  off=4        max=1
divisionid                         uint          1 bits  off=1        max=1
seasonid                           uint          1 bits  off=0        max=1
teamid                             uint          1 bits  off=2        max=1
subdivisionid                      uint          1 bits  off=3        max=1
rank                               uint          1 bits  off=5        max=1
__pad                              pad           2 bits  off=6       
```

### #32 `prestigetokens_s` - 16 bits, 4 members

```
tokenspent                         uint          1 bits  off=8        max=1
tokentype[4]                       uint          1 bits  off=9        max=1
itemunlocked                       byte          8 bits  off=0        max=255
__pad                              pad           3 bits  off=13      
```

### #33 `dlc_t` - 160 bits, 2 members

```
mappacks                           uint         32 bits  off=0        max=4294967295
mtx[128]                           uint          1 bits  off=32       max=1
```

### #34 `behaviortracker_t` - 96 bits, 6 members

```
version                            uint         32 bits  off=56       max=4294967295
numrecords                         int          32 bits  off=16       max=2147483647
effectivecombat                    fixed         4 bits  off=8        max=2
effectivewallruncombat             fixed         4 bits  off=88       max=2
effectivedoublejumpcombat          fixed         4 bits  off=0        max=2
effectiveslidecombat               fixed         4 bits  off=48       max=2
```

### #35 `emblembreadcrumbdata_t` - 128 bits, 1 members

```
markedold[128]                     uint          1 bits  off=0        max=1
```

### #36 `polldata_s` - 16 bits, 2 members

```
pollid                             byte          8 bits  off=8        max=255
optionid                           byte          8 bits  off=0        max=255
```

### #37 `specialcontractdata_s` - 96 bits, 4 members

```
currentvalue                       uint         16 bits  off=80       max=65535
matchesplayed                      uint         16 bits  off=32       max=65535
starttimestamp                     uint         32 bits  off=0        max=4294967295
completetimestamp                  uint         32 bits  off=48       max=4294967295
```

## Enums

### #0 `globalstats_e` - 763 values

Generated into `src/StatsKeys.h`.

### #1 `higheststats_e` - 8 values

```
  0 win_streak
  1 kill_streak
  2 death_streak
  3 highest_score
  4 highest_kdratio
  5 highest_accuracy
  6 highest_kills
  7 highest_score_per_minute
```

### #2 `gamemodes_e` - 2 values

```
  0 publicmatch
  1 leaguematch
```

### #3 `quittypes_e` - 5 values

```
  0 dashboard
  1 timeout
  2 kicked
  3 None
  4 finished
```

### #4 `gametypes_e` - 26 values

```
  0 None
  1 None
  2 None
  3 None
  4 None
  5 hq
  6 None
  7 None
  8 None
  9 None
 10 None
 11 hctdm
 12 hcdm
 13 hcsd
 14 hcdom
 15 hckoth
 16 hchq
 17 hcdem
 18 hcctf
 19 hcconf
 20 None
 21 clean
 22 infect
 23 prop
 24 sniperonly
 25 sas
```

### #5 `weaponstat_e` - 20 values

```
  0 kills
  1 deaths
  2 deathsduringuse
  3 shots
  4 hits
  5 headshots
  6 timeused
  7 used
  8 assists
  9 combatrecordstat
 10 destroyed
 11 backstabber_kill
 12 challenges
 13 challenge1
 14 challenge2
 15 challenge3
 16 challenge4
 17 challenge5
 18 challenge6
 19 challenge7
```

### #6 `weapongroups_e` - 22 values

```
  0 weapon_pistol
  1 weapon_smg
  2 weapon_assault
  3 weapon_lmg
  4 weapon_sniper
  5 weapon_cqb
  6 weapon_projectile
  7 weapon_knife
  8 weapon_special
  9 weapon_shotgun
 10 weapon_launcher
 11 weapon_grenade
 12 weapon_explosive
 13 weapon_masterkey
 14 weapon_grenadelauncher
 15 weapon_flamethrower
 16 specialty
 17 specialgrenade
 18 miscweapon
 19 bonuscard
 20 killstreak
 21 hero
```

### #7 `attachments_e` - 43 values

```
  0 acog
  1 damage
  2 dualclip
  3 dualoptic
  4 dw
  5 dynzoom
  6 extbarrel
  7 extclip
  8 fastads
  9 fastreload
 10 fmj
 11 gl
 12 gmod0
 13 gmod1
 14 gmod2
 15 gmod3
 16 gmod4
 17 gmod5
 18 gmod6
 19 gmod7
 20 grip
 21 holo
 22 ir
 23 is
 24 mk
 25 mms
 26 notracer
 27 precision
 28 quickdraw
 29 rangefinder
 30 recon
 31 reddot
 32 reflex
 33 rf
 34 sf
 35 stackfire
 36 stalker
 37 steadyaim
 38 supply
 39 suppressed
 40 swayreduc
 41 tacknife
 42 vzoom
```

### #8 `variantstattype_e` - 8 values

```
  0 kills
  1 deaths
  2 deathsduringuse
  3 shots
  4 hits
  5 headshots
  6 destroyed
  7 backstabber_kill
```

### #9 `specialiststattype_e` - 12 values

```
  0 kills
  1 kills_ability
  2 kills_weapon
  3 multikill_ability
  4 multikill_weapon
  5 kill_one_game_ability
  6 kill_one_game_weapon
  7 challenge1
  8 challenge2
  9 challenge3
 10 challenge4
 11 challenge5
```

### #10 `clantagfeatures_e` - 14 values

```
  0 red
  1 green
  2 yellow
  3 blue
  4 cyan
  5 magenta
  6 animo
  7 animplus
  8 left
  9 right
 10 cylon
 11 rainbow
 12 move
 13 cycle
```

### #11 `prestigetokentype_e` - 4 values

```
  0 prestige_respec
  1 prestige_unlock
  2 prestige_reset_stats
  3 prestige_extra_cac
```

### #12 `emblembreadcrumbtypes_e` - 2 values

```
  0 default
  1 blackmarket
```

## Record layouts

Recovered from the live asset. Fields marked (?) are inferred from the
values the schema carries rather than from code.

```
asset header
  +0x00  const char* name
  +0x08  int  version
  +0x0c  int  checksum
  +0x20  DDLStruct* structs
  +0x28  u64  struct count
  +0x30  DDLEnum*   enums
  +0x38  u64  enum count

struct (stride 0x38)
  +0x00  const char* name          (null for the root struct)
  +0x08  int  size in bits
  +0x0c  int  member count
  +0x10  DDLMember* members
  +0x18  DDLHash* hash table       (hash32 << 32 | member index)
  +0x20  int  hash count

member (stride 0x48)
  +0x00  const char* name
  +0x08  int  leaf index (?)       index among the struct's leaf members
  +0x10  DDLDef* owner
  +0x18  int  total bits           item bits * array count
  +0x1c  int  item bits
  +0x20  int  offset in bits       within the parent struct
  +0x24  int  type                 0 byte, 1 ushort, 2 uint, 3 int,
                                   4 uint64, 5 float, 6 fixed (?),
                                   7 string, 8 struct, 10 padding (?)
  +0x28  int  struct index         into the struct table, for type 8
  +0x2c  int  min (?)
  +0x30  int  max
  +0x38  int  array count
  +0x40  int  3 on every member    (permission/flags?)

enum (stride 0x28)
  +0x00  const char* name
  +0x08  int  count
  +0x10  const char** values
```


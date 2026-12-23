# Status

`fotgame` loads the 1.27 game data and plays the original campaign's missions. Most of its rules are ported from the original executable. This page says:

- what works;
- what is approximated;
- what is missing;
- what to work on next.

It was checked against the code. In the source, every approximation is labelled where it's used: search for `RECONSTRUCTION` (worked out from data or measurement), `PLACEHOLDER` (a value we chose) and `PORT ADDITION` (a deliberate difference from the original).

## What works

### Data

- `fotgame` reads the retail `core` folder in place: its zip-based `.bos` archives and its loose files, with the engine's override order.
- Every shipped sprite, tile prototype and map parses, and every map renders. The [data tests](porting-guide.md#6-check-your-work) check this against your copy.

### Drawing

- Isometric maps are drawn with the original's projection and its two-pass draw order: floors first, then objects and entities through the original's pairwise sort.
- Sprite layers are tinted by the entity's colour records.
- Time-of-day lighting and light entities work, with flicker, arcs and per-corner shading. The daylight follows the clock during a mission, fading from one light to the next as the original's does.
- Animated tiles, roof fading and hidden "invisible" tiles work.

### Simulation

- The original's fixed 70 ms tick drives everything.
- Animation is driven by the sprites, including frame events (footsteps, sounds, the moment a shot lands) and idle behaviour.
- Movement uses an A* search over a one-unit grid, with the neighbour rule from the original, speeds taken from the sprites, facing and stances. A computer-controlled walker opens a shut door by walking into it and stops in front of it, as in the original. A squad member stops at a shut door, and opens it when the player uses it.
- Doors lock. A locked door opens with its key, a switch that shares its tag, a script, or the Lockpick skill when its Chance to Unlock isn't 0. A laser door, such as a force barrier, answers only a switch or a script.
- Squad members get in and out of vehicles as in the original. Ctrl-click a vehicle and the selection walks up and gets in; Ctrl-click the ground and the selected riders get out there. The best pilot drives, the next one in takes the gun if the vehicle has one, and the rest take the seats. A vehicle someone hostile holds, a moving one, a wrecked one and a full one refuse you with the game's own messages. A rider is off the map until it gets out: nobody sees it or shoots at it. Clicking your vehicle selects its driver, and pointing at it lists who is aboard.
- Vehicles drive as in the original. With the driver selected, click the ground and the vehicle heads there; Shift-click runs it at its Max Run Speed. A point more than 120° off the nose is reached in reverse, and never at a run. It accelerates at its own rate, turns at most its Turning Rate each step, and stops once within 3 m. It climbs a kerb one unit high, and stops dead against anything taller, a closed door, another vehicle or a large creature, such as a robot or a brahmin. It drives over people of normal size, and every step its box covers someone is a hit on them, from a band set by the driver's Pilot skill and doubled at a run. What it runs into is hit too, if it's a large creature and the vehicle is doing half its Max Speed, or another vehicle and it's doing its full Max Speed. A vehicle that crashes faster than its walking Max Speed hurts itself, though its armour usually takes all of it.
- In turn-based play a vehicle takes a turn of its own, last in the round, in squad mode too. The driver gives the order on their own turn, and the vehicle drives on its turn, until it arrives or for at most 7 seconds. A driver can hold 3 AP fewer than their maximum, the cost of driving.
- A vehicle's gun is fired by its gunner. While seated, the gunner holds the gun in hand instead of their own weapon, and fires it like any other: select the gunner and click a target. The gun keeps its own rounds, and its turret rides on the vehicle and turns to what it fires at.

### Combat

- The to-hit sum uses the original's terms and constants.
- Also ported:
  - critical chance and critical effects, and the single-player rule that spares the squad: no critical lands on a target without a BaseAI until the campaign's clock reads three days;
  - weapon modes: a weapon starts in its strongest mode when it's equipped, which for an automatic one is the burst. Enemies choose again every two seconds, and drop to single shots with fewer than 10 spare rounds or when a burst would hit more friend than foe;
  - both hands: an attack comes from the selected one, and each hand's weapon keeps its own rounds, in saves too;
  - ammunition: a weapon is loaded from its owner's pack when it's equipped or reloaded, and its rounds go back there when it's put away. What enemies carry is all they have, and it's left on the body;
  - who can use what: each kind of character is limited to some weapon and armour types, and weapons and armour ask for a minimum of some stats, mostly strength (`Actor::CanUseItem@00558f60`). Anyone can hold a weapon, but attacking with one they can't use is refused. Armour they can't use can't be put on, and gives nothing to someone placed wearing it. Clubs, blades, spears, fists and miniguns can't be used lying down;
  - enemies' hands: every two seconds, an enemy puts away a gun it has no rounds for, and changes to the other hand or its fists. From a short weapon it changes to one that reaches further. It also takes the weapon most likely to hit from its pack, or from the ground within about 2 m, when that one reaches further than the one in hand;
  - burst and spray allotment;
  - the shotgun cone's range multiplier;
  - blasts: grenades, rockets and the other weapons with a damage radius hit everyone within it, the thrower included, and each target rolls its own chance. A missed throw or rocket still explodes, off target;
  - weapons that are used up, such as grenades and molotovs: one is held, and after each throw the hand takes another from the pack;
  - thrown knives, spears, rocks, darts and chakrams leave the hand, which takes another from the pack. The thrown one lands at the target's feet, hit or miss, and can be picked up again;
  - damage, armour and ammunition variants;
  - action-point costs;
  - the turn queue;
  - hit reactions, deaths and blood;
  - vehicles as targets. The squad and the AI shoot at them, through each vehicle's own armour class, thresholds and resistances. Under a fifth of its hit points a vehicle is disabled and can't be driven. At none it's wrecked, everyone aboard is put out behind it, and the kill counts, so mission 4's "vehicle destroyed" failure can happen. The Repair skill and a tool kit mend a damaged vehicle, but not a wreck, so mission 19's broken tank can be repaired and driven off;
  - experience from kills. Each is worth the victim's `XP Reward`, more the higher its level, and everyone in the squad who is still standing gets all of it. In turn-based play it's granted when the fight ends;
  - making enemies. Whether a computer-controlled side and the squad fight is up to that side's regard for the squad, and harming its people lowers it: by 1 for each attack that hits, 2 more for a kill or 4 for a deliberate one, and 5 for attacking a friend or being caught stealing. A regard above 3 is halved first, so one shot can turn a friend. It drifts back a point every 30 seconds of game time, but a side that began neutral never forgives. Killing one of the squad's own, or anyone whose side the map didn't make an enemy, also costs 100 reputation, or 10 if it wasn't deliberate;
  - friendly fire. A friend caught by an attack aimed at someone else takes `bos.cfg`'s `game.friendlyFire` of the damage, a quarter as shipped, and a few actors take none. This goes for the AI's side too. Whoever sets off a blast takes it in full.
- Real-time combat works, and so does turn-based combat, individual or squad. When `bos.cfg`'s `game.turnBasedSingle` asks for it, the first attack switches a fight to turn-based play, and the attacker acts first. Turn-based play ends by itself when a death leaves no AI holding a living target.
- Several of these numbers have been checked against recordings of the original. See [difftest/README.md](../difftest/README.md).

### Characters

- Attributes, derived stats and skills are computed as the original computes them.
- Unarmed attacks come from the race table.
- The levels stored on map actors are applied, with their hit points and the deterministic part of the skill spending.
- The character screen shows a member's whole sheet, in the original's layout, with a description of whatever is clicked. Numbers that equipment, chems or illness change are blue or red. Skill points are spent there: a point raises a skill by one, or two if it's tagged, and costs one point below 100% and two to six above it. Done keeps the changes and Cancel drops them.
- Someone with a perk to take is asked for it when the character screen opens. The list holds the perks they meet the original's requirements for: level, stats, skills and race. Tag! then asks for a skill, and Mutate for the trait to gain and the one to lose. A perk that raises a number on the sheet does so at once, and like the skill points it only counts once Done closes the screen.
- The perks on a character's sheet count. Seventeen that act during play work: Bonus Move, Bonus Ranged Damage, Sharpshooter, Better Criticals, Silent Running, Healer, Swift Learner, Lifegiver, Brutish Hulk, Hit the Deck, Pickpocket, Bluff Master, Flower Child, Psychotic, Rad Child, Cancerous Growth and Talon of Fear.
- All eight skills work: sneak, lockpick, steal, traps, first aid, doctor, science and repair.
- Stealing opens the original's window over the mark. Each item taken, or slipped to them, is an attempt of its own, with the original's odds and action-point cost: the mark's perception and own Steal, the item's weight, whether the thief is behind them or hidden, and whether they are asleep or on the ground. Being caught closes the window and turns their side against the squad.
- Looting works for containers, corpses and items on the ground, with the original's reach and weight rules and loot window.
- An item dragged out of the inventory onto the world is dropped at the squad member's feet, and anyone can pick it up again.
- Critical hits injure the torso, head, eyes, groin, an arm or a leg, with the original's costs: stats for the head and eyes, hit chances for the attacker and the target, no attacks with a broken arm, no kicks or running with a broken leg, and the Pilot skill. A doctor heals them one at a time, or all of them on a critical success. Hours heal the torso, head and groin, and the others with luck.
- The squad heals as the hours pass, on the road too, by each member's healing rate. Bad radiation turns that rate negative, and then the hours can kill.
- Food, drink and chems work: a double click on one in the inventory takes it. Healing rolls in the item's range, raised by the healing rate. A chem runs through its stages, each with its own changes to stats and hit points, with stats kept within the race's limits, and may end in withdrawal for someone who got addicted. Too much is an overdose, which can kill. Robots can't take any. What is at work in a squad member travels with them from map to map and is saved.
- Radiation and poison harm. The maps' radiation zones, glowing people and the weapons that say so add points, as many as the damage they do. Poison takes a tenth of its points in hit points at a time, sooner the more there is. Radiation lowers stats and healing in five steps from 100 points up. Only a resistance of 100% helps, as in the original.

### Mission scripting

- Triggers, conditions and actions work, with the original's evaluation model.
- Also working: objectives, speech text, world text, experience and reputation, mission and campaign variables, timers, the debrief, and hostility from the map's team matrix. The squad's player is always on team 1, as in the original, even on the maps that give that player no team.
- The first campaign mission plays from its opening to its debrief.
- The bunkers' scripts move the campaign on: they open the next missions, show the briefing, and add recruits and quartermaster stock.

### AI

- The desire model is read from `tables/aitable.txt`.
- Ported from the original: detection, target choice, the think cadence, controllers and waypoints, the squad's sentry modes, and idle wandering and looking around.

### Interface

- Everything is drawn with the game's own fonts, style file, art and cursors:
  - the game bar;
  - the inventory: the original's panel, with item pictures, a category filter, numbers and descriptions;
  - the character sheet, Pip-Boy, skilldex and in-mission menu;
  - the loot window, tooltips and the message list.
- Text comes from the game's locale files.

### Campaign

- The front end works:
  - the title and single-player menus;
  - the tutorial and custom mission lists;
  - character selection with the five pregenerated characters;
  - Pip-Boy briefings and debriefs;
  - loading and end screens.
- One clock runs through the campaign: a mission starts at the time the last one or the trip there left off, except on the few maps that name an hour. The world runs through three hours for every hour played.
- On the world map, the squad travels at the original's speed over the terrain-speed map, and random and special encounters come up at the original's odds. A special encounter becomes a place on the map. The forces of a random one stand on its map 30 to 50 m from the squad, with the original's numbers, levels, colours and leftover gear. The good ones are the squad's friends, and everyone else fights everyone.
- The bunker works: recruits, and the quartermaster's issue.
- The squad carries over between missions.

### Saves

- `fotgame` reads and writes the original's `.sav` container, header and campaign block.
- Saves written by the original load in `fotgame`.
- A mission save keeps how far the mission's script has got: the triggers left and the actions under way, variables, timers, objectives, kills, and how the sides regard each other. It also keeps what play has changed about doors, containers, switches and other objects, and what everyone wears and carries, containers and bodies included. The items are in the entities' own records, as the original has them. The script's parts are read and written in the original's layout, which hasn't been tried with a mission saved by the original.
- Mission worlds are written in the original's layout. A shipped save's mission world re-emits byte for byte.
- Loading a save made during a mission, from the title menu or the in-mission menu, goes back into that mission.

### Sound

- Sound effects are positional. Each kind has the original's distances, volume and limits: one sound per source, three per channel. The fall-off, the pan and the final levels follow the Miles library's own arithmetic.
- Also working: footsteps by floor material, ambient sound zones that fade as the view comes and goes, music, speech, and MP3 on every platform.

### Builds

- Native builds with CMake, and a browser build with Emscripten.
- Release zips for Windows, macOS and Linux. Opened with no options, as a double-click does, `fotgame` finds the game or asks for it, and starts the campaign.

## History

| Milestone | Delivered |
|---|---|
| 1 | `sprview`: the `.spr` container and ZAR images. |
| 2 | `mapview`: `.til` and `.mis` files, the isometric projection, whole-map renders. |
| 3 | Entities on the map: `<esh>` records, `.ent` prototypes, colour records, facing. |
| 4 | Every map renders. The tint as a per-palette transform, roof fading, invisible tiles, spawn-point selection. |
| 5 | Scene lighting from the world clock and light entities. The draw-order repair pass. |
| 6 | The first interactive build: an SDL2 window, the 70 ms tick, animation, idle behaviour, scrolling, picking. A browser build. |
| 7 | Movement: the walkability grid, the A* search, speed from the sprites, facing, doors. |
| 8 | Combat: to-hit, criticals, bursts, damage, armour and ammunition, action points, the turn queue, hit reactions, blood. |
| 9 | The interface, with the game's own fonts, style file and art. |
| 10 | Mission scripting. The first mission plays to its debrief. |
| 11 | The AI. |
| 12 | The campaign: the campaign file, the world map, the bunker, recruits, the quartermaster, vehicles, saves. |
| 13 | Fixes from play-testing: facing, actors stacking up, animated tiles, idle behaviour. Sound and music. |
| 14 | Render interpolation, as a switchable port addition. A fix for actors stuck on their first frame. |
| 15 | `.bos` archives read in place. The browser build stopped bundling game data. |
| 16–18 | Fixes from play-testing: names, selection, the game's own mouse controls, looting, unarmed attacks, item icons, cursors, talking, the eight skills, run modes. |
| 19 | Lighting from the clock at mission start, tooltips, the sentry buttons. |
| 20 | The front end: menus, character selection, the Pip-Boy briefing. `sprtrim`, minimp3, derived stats on every combatant. |
| 21 | JPEG backdrops, loading screens, end screens. |
| 22 | World overlays and interface details, matched to reference footage of the original. |
| 23 | The save format, recovered from a save written by the original. Real saves load. |
| 24–25 | Our saves fixed after the original refused two test saves. Levelled actors, the shotgun cone rule and the difficulty table, all from the original. |
| 26 | The difftest logger records positions and stances. |

Differential-testing passes ran alongside milestones 22–25. Code comments tagged `MILESTONE n` follow this numbering, give or take one for work that ran in parallel.

## Approximations

### Simulation and movement

| Rule | What we do | Why |
|---|---|---|
| Walking speed | The sprite's per-frame distance, multiplied by 1.0. | The original also multiplies by a per-entity speed factor whose code we haven't found. |
| Idle pauses | Actors breathe continuously. | The original pauses between idle cycles for a time we haven't recovered. |
| What blocks movement | A tile blocks a cell if it rises more than 3 world units above it. | The original's occupancy test isn't recovered. |
| Crowding | Searching for a free spot stops after 8 rings. An actor replans after 3 blocked ticks. Actors don't step aside for each other; they wait. In turn-based play, an AI walker held up this way keeps its turn, and the queue waits with it. | The original's limits, and its local avoidance, aren't recovered. Nor is what `Actor::Move@0055ba20` does when a step is blocked by something other than a door. |
| Doors | A door with a sensor opens and closes with the original's Sensor Open and Sensor Range rule. Any other door stays as it is until something uses it. A computer-controlled walker that walks into it opens it, unless it is an animal, a turret or a robot. A squad member stops in front of it, and opens it by using it. An Auto Close door closes Time Open seconds after it opens, once nobody stands in the doorway. A locked door opens for nobody, and when closed it blocks movement. Where the navigation grid takes a roof or an upper storey above the door for the floor, it doesn't block, and neither do the walls beside it. | The navigation grid's floor sits up to 22 units above the doors on it, so whether a walker is on a door's storey is judged from a height window. The timing of the sensor's rechecks isn't recovered. |
| Formations | The squad spawns on a ring of radius 6 world units around the spawn point. A group move spreads members over a fixed eight-slot ring. | `SpawnEntityGroupInFormation@004f5a10` and `ComputePlayerGroupCentroid@0049b770` aren't recovered. |
| Animated tiles | One map-wide counter, one frame per tick. | Inferred from a sprite that plays the same frames, and from FreeFT. |
| Smooth movement | Positions are interpolated between ticks. This is a port addition; `--no-interp` turns it off. | The original moves actors once per 70 ms tick and doesn't interpolate. |
| What stops a vehicle | The vehicle's box, Width by Length turned to its heading, is tested against the navigation grid: a cell with no floor, or under a tile that isn't Ethereal and rises more than one unit, stops it. Closed doors, other vehicles and large creatures stop it by their boxes. A vehicle sits on the grid's floor, with no gravity or bounce. | The original sweeps the box through each tile's collision lines (`Vehicle::CheckBoundingBoxCollisionEntities@00580d80`), which the port doesn't load. |

### Combat

| Rule | What we do | Why |
|---|---|---|
| Light in the to-hit sum | Fixed at 1. | `TraceLightVisibilityToEntity` isn't ported. |
| Vehicle and targeting-computer to-hit terms | Not applied. | Recovered from the original, but not implemented. |
| Line of fire and cover | Walks the navigation grid, using tile flags (ethereal, window, cover, climbable) whose meanings come from the data. | The original uses a swept-box search through the map. |
| Vehicles in the turn queue | Only a vehicle with a driver is queued, and whether its turn is over is checked every tick. | The original queues every vehicle of a side and asks at each think, every 0.25 s; an empty vehicle's turn ends as soon as it starts, so neither shows. |
| Bursts | Shots are allotted with the original's rule. Each target that takes a hit rolls one critical, as the original does, using our single-shot critical chance with the target's capped burst chance. | Whether the mode's damage multiplier applies to burst rolls is still open, and the original's critical chance (`CalculateAttackApproachScore@0061c170`) isn't ported. |
| Blasts | A blast goes off at the moment of the throw or shot. A wall between the thrower and where a missed throw lands doesn't stop it. Each victim's critical uses the burst rule above. The blast's knock-over and stun aren't applied, and the AI doesn't avoid catching its own side. | The projectile's flight (`CombatFX`), `ApplySecondaryDamageEffects@00619cb0` and `ChooseWeaponModeAvoidingFriendlyFire@00520ac0` aren't ported. |
| Enemies lying down | An enemy with a weapon that can't be used lying down gets up to a crouch to attack. | How the original's AI gets them up isn't found. |
| Death animations | Chosen from damage type and overkill. | Mapped from the sprite sequence names. |
| Melee modes with no stated range | 2 m. | Every shipped melee mode that does state a range says 2 m. |

### AI

| Rule | What we do | Why |
|---|---|---|
| Choosing a behaviour | Ranks behaviours by desire × the nature's preference. | The original sorts by current desire alone. It reaches the same behaviour by another route, so this hasn't been changed yet. |
| Detection | Uses our scene lighting sampled at the feet. One branch of the formula is never taken. | Inputs approximated. |
| Advance, retreat, flank, cover search, hearing combat | Fixed distances: 80% of weapon reach, a 60° flank, a 12-unit cover search, a 40 m hearing radius. | Reconstructions. |
| Healing others, eating corpses, laying or disarming traps, raising alarms | Recognised, but do nothing. | Not ported. |
| Random wandering | Gated on the `Rand Move` property, with a fixed stride and timing. The forces of a random encounter have it: the good, the bad and every fourth force drift towards the middle of the map, the others anywhere. | The original's flag is set only by the encounter spawner. Its stride isn't recovered, nor what the forces without the pull to the middle do. |
| Levels in random encounters | Follow the level of the squad's first member. | The original goes by the player's own character, whom the port doesn't tell apart. |

### Mission scripting gaps

- **Trigger conditions.** Right Click on Tab, Weapon Mode Equals and Multiplayer Map Restart always return false. None of the shipped missions uses them. Gui Open's "Main" is our in-mission menu, a guess.
- **Quantity kinds.** These count as 0: Skill, Trait, OptionalTrait, Moving, Running, Unconscious. None of the shipped missions uses them. Attribute checks support only hit points and action points.
- **Reputation.** The squad leader carries the campaign's reputation, as the original's actor does. Our campaign keeps one total, so a leader who changes between missions takes it along.
- **Actions.** Play Bink Movie is logged and does nothing. Show Timer records that a timer shows, but nothing draws it.
- **Timing.** Speech stays up for 4 s and world text for 5 s. Both are placeholders.
- **Random ranges.** A random range in a condition uses its lower bound. Every shipped range has equal bounds, so this is exact on shipped data.
- **Campaign actions.** Each tag of recruits or stock counts once in a campaign, and a mission's briefing opens only the first time. The port loads a bunker afresh on every visit, so its triggers fire again; the original keeps the bunker's state. The mission tally that Mission Complete adds to each squad member isn't kept.
- **Object script state.** Each object keeps its own on/off state, as the original does, and starts from its map record.
  - Setting it opens or closes a door, and switches a light on or off. For alarms, traps and turrets it only records the state; their own effects aren't modelled. A broken alarm ignores it.
  - A power node starts on and stays on until a script sets it, because the port keeps no power.
  - Using a switch turns it on or off, and also works the doors and gun turrets that share its tag. A door opened this way stays open, unless it has a sensor or Auto Close. A closed, locked door is unlocked first.
  - Using an alarm sets it off. Someone hostile to the alarm's side breaks it instead, and a broken alarm can't go off, even when a script sets it. What an alarm going off does to its side isn't modelled.
  - A science console (`ScienceSwitch`) works only through the Science skill. A plain use just describes it. A successful roll, against the console's Science Difficulty, throws it like a switch. Mission 25's generators, which share their console's tag, turn on or off with it.

### Interface

- **Layouts.** Many are measured from reference footage of the original: the minimap's zoom levels, the hit-point bar colours, the end-turn panel, the menu and skilldex positions, and tooltips.
- **Options.** The in-mission Options page shows only the four volume settings.
- **Inventory.** These are missing:
  - using a book or a first aid kit from the pack;
  - using an item from the pack on someone else, or one held in a hand;
  - choosing how many of a stack to drop: all of it goes;
  - giving an item by dropping it on a squad member's tab;
  - the prompt for how many of a stack to move (whole stacks move);
  - ammunition's damage and penetration in its description.

  The filter menu's frame, and a click on the description to go back to the numbers, are guesses.

### Campaign

| Rule | What we do | Why |
|---|---|---|
| Chems on the road | The time spent travelling counts towards each chem's stages. Stages that end on the way take effect one after another once the next map starts. | How the original carries a chem at work from one map to the next isn't traced. |
| How often encounters are rolled | Ten times per second of travel, at any frame rate. | The original means to do this too (its 1.25 patch notes say the frame rate should not alter the chance), but its timer never catches up with the clock, so it rolls on every frame (`TrySpawnRandomEncounter@006bad60`). |
| What the squad brings to travel | Nothing. A vehicle doesn't make travel faster, and the Pathfinder, Explorer and Scout perks have no effect. The player isn't asked whether to avoid an encounter that the squad's Outdoorsman skill has spotted. | The port keeps no vehicle on the world map. The question isn't ported. |
| Time on the road | The clock runs as the original's does at 60 frames per second, at any frame rate: the date moves on about 20 hours per second. | The original adds the same amount on every frame, however long the frame took (`UpdateCampaignDateTimeDisplay@006b58d0`). |
| Quartermaster | Each unarmed member gets a rifle, else an SMG, a pistol or a blade; armour if they have none; and 50 rounds that fit the weapon in hand. Nobody gets what they can't use. | There's no quartermaster window yet. |

### Sound

These are reconstructions:

- which sound file family an event plays;
- the listener's height: the floor under the middle of the view, where the original uses the height of whatever the view was last put on;
- the choice of combat music.

There's no pitch variation, and there are no music overlays or vehicle engine sounds.

### Lighting

- Daylight ground draws about 16% brighter than reference footage of the original. The cause isn't known.
- Colours near sunrise and sunset haven't been checked.
- Luma weights for desaturation use BT.601, because the original's constants are unresolved. This has no visible effect on shipped data.
- The size of the depth interval used by the draw-order sort is a reconstruction. Its direction is the original's.

### Saves

Our writer differs from the original's in these ways:

- **Mission script state** in saves made before `fotgame` kept it isn't there to restore, so the script restarts from the map's initial state.
- **A few script results** the original's `<world>` has no place for are in the block with the roster: the mission's experience and reputation, whether it's complete, the debrief's lines and the death text.
- **Ambient sounds** start afresh after a load, where the original saves how each was playing.
- **Things on the move** are saved as having arrived: a door that was opening is open.
- **Some records are missing.** No `<baseAI>` or `<combatFX>` records are written.
- **The squad's experience and the chems at work** are kept in a block after the save's file list, with the roster, not in the actors' records. A mission save restores them to the squad, and the levels follow from the experience.
- **World-state fields** in `<sgd>` are written as zeros, apart from the clocks and the tick count.
- **The movie queue** is written empty.

See [the save format](../kit/formats/saves.md#how-our-writer-differs).

## Missing

| Feature | Notes |
|---|---|
| Character creation and modification | Character selection's CREATE and MODIFY buttons only print a message (`WCharacter@00458b40`). The Tough Guy option, which doubles the experience from kills and allows saving only in a bunker, is on the same screen. |
| Multiplayer | Not part of this port. |
| Options and credits on the front end | The title menu's entries only print a message. |
| Movies | Bink isn't decoded. The intro, mission movies and the Play Bink Movie action are skipped. |
| Overwatch | Ending a member's turn doesn't put them on overwatch. |
| Vehicle controls | The driver's hand doesn't show the steering wheel, and a rider's INV doesn't open the vehicle's own inventory. A turret faces its target at once rather than turning at its own rate (`VehicleWeapon::TurretMaybeRelated@005d5b60`). |
| Vehicle damage | A wreck's `...Overlay` sequence, drawn over the explosion, isn't drawn, and a targeted shot can't single out the driver. The repair of a vehicle that names a "Required Repair Object" isn't ported; no shipped vehicle names one. A door or other object a vehicle runs into takes no damage, and nor do the crash and run-over sounds play. |
| Trading and gambling | No barter or gambling screens. The quartermaster's issue is automatic. |
| Targeted shots | No called-shot interface, so every shot is uncalled. |
| Critical effects | Someone knocked over or out is on their feet right after the fall, but counts as down, so easier to hit, until a doctor helps. Weapon-damage criticals do nothing. Nor do drop-weapon ones, but that is the original's behaviour too: `Actor::ActorDisarm@005504c0` refuses any weapon that can be removed. |
| Injuries | Nobody complains about theirs aloud, and first aid doesn't leave bandages. |
| Warning boxes | The game screen doesn't show the boxes that name what ails the selected character (`BuildActiveStatusEffectStringList@00478ed0`). |
| Radial attacks | The one weapon with a Radial spread, a robot's electrical discharge, hits only its target (`ApplyRadialWeaponAttack@006157b0`). |
| Radiation and poison | Someone who glows doesn't give off light, and the Geiger counter doesn't click. What a trip does to poison in the original isn't traced; here it waits. |
| The rest of chems | An overdose that doesn't kill doesn't knock anyone out, and fruit does nothing special for someone with the Way of the Fruit perk (`Consumable::ApplyFruitConsumableEffect@005c5840`). |
| The other perks | A perk that changes a number does so when it's taken, and the sheet keeps the result. The rest act during play, and apart from those under Characters they can be taken but do nothing yet. Examples are Bonus Rate of Fire, Slayer, Light Step and Steady Arm. |
| The rest of the character screen | The Kills tab is empty, and the Status tab shows only the rank and what ails the character. The original also lists reputation there. |
| Other campaigns | Only `bos.cam` loads. Custom single missions do load. |
| Multi-level movement | Ctrl + click (force move to the same level) is accepted but ignored. |

## Not yet verified

- **Whether the original loads our saves.** Two earlier attempts were refused, and both causes have been fixed. A test with the current writer, plus saves that mix one section of ours into a real save, is still to be run. The original has no command-line option to load a save, so this needs a person.
- **A GOG installation.** We develop against the Steam release. GOG's `BOS.exe` is identical to Steam's.
- **Combat numbers still open in differential testing.** See [difftest/README.md](../difftest/README.md#what-the-recordings-found):
  - a constant +2 on the player's shots;
  - the burst damage multiplier;
  - per-record to-hit and critical replays;
  - one recruit's maximum hit points.

## Roadmap

### Good first issues

None are open right now. Start with the bigger items below.

### Bigger items

| Item | Where to start |
|---|---|
| **Radial attacks, and what blasts still lack.** | `ApplyRadialWeaponAttack@006157b0`, reached from `FinalizeCombatMessageFields@00611730`; `ApplySecondaryDamageEffects@00619cb0`. Check blasts with difftest `DMG` and `ATTACK` records for thrown weapons. |
| **The burst damage multiplier.** We apply the mode's multiplier, as `Weapon::GetMinDmg@005d9930` does. Two recordings disagree on whether the original's rolls include it. | Record a session with burst fire, using the current logger. See [difftest/README.md](../difftest/README.md). |
| **Testing our saves in the original.** | Copy a save written by `fotgame` into a separate copy of the game, and open it from Load Game. Report what happens. |
| **Squad formation geometry.** | `SpawnEntityGroupInFormation@004f5a10` and `ComputePlayerGroupCentroid@0049b770` aren't recovered yet. |
| **Character creation and modification.** | `WCharacter@00458b40` in its create mode. The art ships with the game. `ui_screens.cpp` already draws the character sheet. |
| **Front-end options and credits.** | `WOptionsGameMenu@004acfe0`, and the main menu's command handler. |
| **Local avoidance.** | `ComputeObstacleAvoidingMoveVector@00536290`. |
| **Light in the to-hit sum and in detection.** | `TraceLightVisibilityToEntity`, called from `ComputeWeaponAttackHitChance@00615e80`. |

### Not planned

- **Multiplayer.**
- **Bink video.** Only if a clean-room decoder becomes available.

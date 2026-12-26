# SWITCHBOARD

`alexs.switchboard` 0.1.4, by Alex Sánchez. MIT licence.

"Strat 5." "Brake-by-wire to default." "KERS off." Racing drivers spend the race on the switches of the steering wheel,
and SWITCHBOARD brings that to F1 25. During the session your car develops technical faults that fit its era, and you
fix them from a page of the MFD, against the clock and without lifting. It is not a mod that just breaks your car:
every fault has a fix.

## How it plays
1. **A fault appears.** A small card opens on your HUD and the engineer tells you on the radio.
2. **You find the fix,** on the SWITCHBOARD page of the MFD (STRAT, BRAKE SYSTEM, ENERGY, ECU, COOLING or AERO DEVICE) or
   with the quick fix button.
3. **Act in time.** An ignored fault gets worse lap by lap, and so does a wrong change on the system that is failing.
   At its last chance the card turns red and stays open. Once it is past saving, it says "No fix".
4. **A fix costs something while it is on:** less power, longer braking... When the engineer says it is safe, put the row
   back to NORMAL.
5. **Some faults can be reset in the pits,** for a few extra seconds in the box.
6. **ASK ENGINEER** gives you a clearer hint, for a few points of the session's score.

With no fault, the rows do nothing: there is no switch that makes the car faster.

### The screen
A card when something happens, a small tag while there is still something to know, and nothing when all is well. The
setting **Always show the screen** keeps the tag on. It is an entry of the game's own **HUD editor**: move it, resize it
or switch it off there. Switched off, the quick fix button does nothing either: you could not see its options.

### The quick fix
One button instead of the MFD. The first press opens the options and marks none, so a stray press never changes the car.
Each later press marks the next one. Stop pressing and the marked one applies after 1.5 seconds; with none marked, it
closes. One of the options is the fix, another makes the fault worse, and the ones you have tried are crossed out.

Choose the button in the settings: a key, a pad button or a mouse button (**Quick fix button**), or one of your steering
wheel (**Quick fix on a wheel**, then **Set wheel button** and hold it for a second). The game still gets that button, so
pick one it does not use. The d-pad of a wheel does not count as a button. On a pad, avoid the d-pad: the game's left
stick holds it too, so a press is ignored while you steer that way.

### Signs
The faults that grow slowly (temperatures, pressures, a drifting sensor) give a sign a couple of laps before: the card
says "Watch". Put the fix on and keep it on, and the fault never comes. Another value of that row brings it at once.

### The first race, and quiet races
Your first race of 3 laps or more brings one easy, guided fault. After a race without any fault of yours the next one is
more likely to have one, and after two in a row the third has one for sure (not with the frequency at Few).

### Practice faults
In free practice, choose a fault in the settings (also from the pause menu) and press **Start practice fault**. It plays
like a real one, a stage a lap, with no score and no consequences, and the car is left as it was.

Faults happen by themselves in races, sprints and qualifying, never in practice. Rivals have them too in races and
sprints: they lose pace for a few laps, and the screen tells you who. If you had a fault, a debrief at the end lists each
one, what you did and a score from 0 to 100.

**In career mode** the team's trust in you moves with that score and carries over between races. With a lot of trust you
get fewer faults and clearer hints; with little, more faults and poorer hints.

## Every era has its own faults

| Fault | Seasons | Fix |
|---|---|---|
| ENGINE TEMP | all | COOLING: MAX |
| FUEL PRESSURE | all | ECU: DEFAULT |
| SENSOR DRIFT (pits) | all | ECU: BACKUP SENSOR |
| BRAKE TEMP | all | BRAKE SYSTEM: COOL |
| HYDRAULICS (pits) | all | STRAT: 1 (MAP 1 until 2013) |
| REFUEL VALVE (pits) | 2008-2009, where the race refuels | ECU: RESET |
| FRONT FLAP | 2009-2010 | AERO DEVICE: FLAP RESET |
| F-DUCT | 2010, teams that had it | AERO DEVICE: F-DUCT OFF |
| KERS TEMP | 2009 (cars with KERS), 2011-2013 | ENERGY: CHARGE ONLY |
| KERS FAILURE | 2009 (cars with KERS), 2011-2013 | ENERGY: KERS OFF |
| KERS CONTROL (pits) | 2009 (cars with KERS), 2011-2013 | ENERGY: KERS RESET |
| DRS STUCK OPEN | 2011-2025 | AERO DEVICE: DRS DISABLED |
| DRS STUCK SHUT (pits) | 2011-2025 | AERO DEVICE: DRS RESET |
| BBW FAULT | 2014-2026 | BRAKE SYSTEM: DEFAULT |
| MGU-K TEMP | 2014-2026 | ENERGY: HARVEST ONLY |
| MGU-K FAILURE | 2014-2026 | ENERGY: OFF |
| MGU-H FAULT (pits) | 2014-2025 | STRAT: 2 |
| FUEL FLOW | 2014-2025 | ECU: BACKUP SENSOR |
| PORPOISING | 2022-2025 | STRAT: 3 |
| AERO STUCK X | 2026 | AERO DEVICE: Z-MODE LOCKED |
| AERO STUCK Z (pits) | 2026 | AERO DEVICE: AERO RESET |
| BATTERY TEMP | 2026 | COOLING: MAX |

(pits): it can also be reset in the pits.

**FUEL FLOW is the one to respect:** ignore it in a race or sprint and you are disqualified, even with Retirements off, as the real
rule did.

SWITCHBOARD reads the season from each car, so it is made for the game's own 2025 grid, the 2026 cars and the season
packs (SWOFTY 2008-2024 and other authors'). A car whose season it can't tell only gets the faults every car can have.

## Settings
- **Engineer hints:** Engineer (the exact fix), Hint (a clue, the default) or Blind (only the system that fails).
- **Fault frequency:** Few, Normal or Many. Normal is made for 0 to 2 faults of yours per race.
- **Quick fix button, Quick fix on a wheel, Set wheel button:** see above. No button is set at first.
- **Practice fault, Start practice fault:** see above.
- **Engineer voice:** on by default. Turn it off if you use another engineer add-on; the text stays.
- **Always show the screen:** off by default.
- **Rival failures:** on by default.
- **Retirements:** off by default. On, a fault left unfixed can end your race; the game shows it as a disqualification.

## The engineer's voice
The engineer's lines are spoken by an **AI voice**: the stock voice **George** (`bm_george`) of
[Kokoro-82M](https://huggingface.co/hexgrad/Kokoro-82M), under the Apache License 2.0 (`LICENSE-KOKORO`). It is not a copy
of a real person. The lines are in English and go through the game's own engineer radio, with its volume and subtitles.
The game's own radio always comes first.

## Good to know
- It is off in multiplayer rooms, and it isn't made for Co-op.
- It only acts on the session in progress: every effect is taken off when the fault is fixed or the session ends. The one
  thing that stays in a career is a little extra MGU-K wear from the MGU-K TEMP and KERS TEMP faults, while they last.
- After a game update, if the launcher can't change the car yet, the faults, the page and the pit stops keep working
  without effects on the car, and the screen says "Limited".
- **An early version.** The faults have been played in 2008, 2009, 2014 and 2022 cars, in short races, and players' logs
  show it starting in career mode, in qualifying and with the 2026 cars. The new screen, the quick fix (wheels included),
  the signs, practice, the voice and pit resets are tested with the addon's automated tests. Reports are welcome: use
  **Send logs** in the launcher.

## Needs
- Swofty Launcher 1.13.18 or later. Steam.
- The experimental features `overlay` and `telemetry`.

## Build
```
native\build.bat          :: the DLL
native\build.bat test     :: the DLL and its tests
native\build.bat sim      :: the simulator: the faults without the game
native\build.bat preview <dir>  :: the screen in every state, as pages, without the game
```
Eras, teams and faults are data (`data/`): a new fault or season is a JSON edit. The Swofty SDK headers in
`native/include` are MIT, by Jacob Nardella (`LICENSE-SDK`). The screen's font is Barlow Semi Condensed
(SIL Open Font License, `data/fonts/OFL.txt`). A line of the engineer's that changes needs its audio made again: each file
in `audio/` is named after its exact words (`native/src/voice.cpp`).

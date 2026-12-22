# SWITCHBOARD

`alexs.switchboard` 0.1.1, by Alex Sánchez. MIT licence.

"Strat 5." "Brake-by-wire to default." "KERS off." Racing drivers spend the race on the switches of the steering wheel,
and SWITCHBOARD brings that to F1 25. During the session your car develops technical faults that fit its era, and you
fix them from a page of the MFD, against the clock and without lifting. It is not a mod that just breaks your car:
every fault has a fix.

## How it plays
1. **A fault appears.** The steering-wheel screen lights up and the engineer sends you a message (text only).
2. **You find the fix** on the SWITCHBOARD page of the MFD: STRAT, BRAKE SYSTEM, ENERGY, ECU, COOLING or AERO DEVICE.
3. **Act in time.** An ignored fault gets worse lap by lap, and so does a wrong change on the system that is failing.
   Once it is past saving, the engineer says so and the screen shows NO FIX.
4. **A fix costs something while it is on:** less power, longer braking... When the engineer says it is safe, put the row
   back to NORMAL.
5. **Some faults can be reset in the pits,** for a few extra seconds in the box.
6. **ASK ENGINEER** gives you a clearer hint, for a few points of the session's score.

With no fault, the rows do nothing: there is no switch that makes the car faster.

Faults happen in races, sprints and qualifying, not in practice. Rivals have them too in races and sprints: they lose
pace for a few laps, and the screen tells you who. At the end, a debrief lists each fault, what you did and a score
from 0 to 100.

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
- **Rival failures:** on by default.
- **Retirements:** off by default. On, a fault left unfixed can end your race; the game shows it as a disqualification.

The steering-wheel screen is an entry of the game's own **HUD editor**: move it, resize it or switch it off there.

## Good to know
- It is off in multiplayer rooms, and it isn't made for Co-op.
- It only acts on the session in progress: every effect is taken off when the fault is fixed or the session ends.
- After a game update, if the launcher can't change the car yet, the faults, the page and the pit stops keep working
  without effects on the car, and the screen says so.
- **An early version.** It has been played in 2008, 2009, 2014 and 2022 cars, in short races. Career mode, qualifying,
  2026, flashbacks and pit resets have only been checked outside the game. Reports are welcome, with the `loader.log`
  of the session.

## Needs
- Swofty Launcher 1.10.128 or later. Steam.
- The experimental features `overlay` and `telemetry`.

## Build
```
native\build.bat          :: the DLL
native\build.bat test     :: the DLL and its tests
native\build.bat sim      :: the simulator: the faults without the game
```
Eras, teams and faults are data (`data/`): a new fault or season is a JSON edit. The Swofty SDK headers in
`native/include` are MIT, by Jacob Nardella (`LICENSE-SDK`).

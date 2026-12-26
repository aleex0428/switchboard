# Changelog

## 0.1.4

### Fixed
- **Faults while you watch the highlights.** Opening View Highlights after a race started a new run: faults were planned for the playback, the engineer talked about them and their effects went on the cars. Nothing happens now in the highlights or in a saved replay.
- **The race's debrief lost** if you opened the highlights before leaving. It now comes when you leave them.
- **Your team's trust not moving** after such a race, in career mode. It does now, with that same debrief.
- **Laps counted during a replay.** The replay after a race and the one of a flashback could move the faults on. They wait now until you are back on track.

## 0.1.3

### Fixed
- **The battery's percentage turned into a very long number** and stayed that way for the rest of the session. It could happen whenever a fault or its fix cut all the deployment: ENERGY on HARVEST ONLY, OFF, CHARGE ONLY or KERS OFF, or the last stage of any MGU-K, KERS or battery fault.
- **The MGU-K and the Energy Store showed broken in HQ** after one of those, in career mode. The deployment is now cut in another way that doesn't break them. If your career already has it, fitting another MGU-K and Energy Store in HQ should clear it.

## 0.1.2

A new screen, a one-button fix, a spoken engineer, and a way to learn it.

### Added
- **Quick fix.** One button of your keyboard, pad or wheel opens a few options; each press marks the next one and it applies when you stop. The MFD page is still there.
- **The engineer speaks.** All his messages have a voice now (an AI voice, Kokoro-82M's stock voice George), through the game's own radio. Turn it off in the settings if you use another engineer add-on.
- **Signs before nine of the faults.** Put the fix on in time and the fault never comes.
- **Practice faults.** In free practice, pick any fault and try its fix, with no score and no consequences.
- **A guided first race.** Your first race of 3 laps or more brings one easy fault that tells you what to do.
- **Always show the screen**, a new setting, off by default.

### Changed
- **A new screen.** A small, clear card when something happens, a tag while there is still something to know, and nothing when all is well. It takes about a third of the space. Your place for it in the HUD editor is kept.
- **Fewer empty races.** After a race without any fault of yours, the next one is more likely to have one, and after two in a row the third has one for sure. Not with the frequency at Few.
- **No score for a session without faults.** Only a short "No faults".
- **Shorter, clearer engineer messages.**
- **Needs Swofty Launcher 1.13.18 or later.**

### Fixed
- **A fault that could not be fixed without a mistake first.** If its row was still on the fix from before, the game never saw a change. The row now goes back to NORMAL by itself when the fault comes.
- **Disqualified on the finish line.** An ignored FUEL FLOW fault could reach its last stage as you took the flag, mostly in short races. Nothing gets worse at the finish now.

## 0.1.1

- **Needs Swofty Launcher 1.10.128 or later.** SWITCHBOARD needs that version to notice a multiplayer room and stay off in it.
- The package includes the licence of the Swofty SDK.

## 0.1.0

The first version.

- **22 different technical faults for every era of F1,** from the V8s of 2008 to the active aero of 2026. Each car only gets the faults of the systems it has: KERS in 2009 only for the teams that ran it, the F-duct in 2010, the MGU-H from 2014 to 2025.
- **A SWITCHBOARD page in the MFD** to fix them: strategy, brakes, energy, ECU, cooling and aero, with the names of each era.
- **Faults get worse** if you ignore them or touch the wrong switch. A fix costs some pace while it is on. Some faults can be reset in the pits.
- **An engineer on the radio** (text) with three levels of hints, and ASK ENGINEER when you need more.
- **A steering-wheel screen** you place in the game's HUD editor: lights, the fault, the laps left and the rivals' troubles.
- **Rivals have faults too** in races and sprints.
- **A debrief** with a score at the end of the session, and a **team trust** that carries over in career mode.
- Settings: engineer hints, fault frequency, rival failures and retirements.

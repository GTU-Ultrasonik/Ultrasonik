# Ultrasonik

**Vision-based ping-pong ball levitation and control system**  
CSE396 — Computer Engineering Project, Gebze Technical University | Team Ultrasonik

> **Status (31 December 2026):** the rig flies. A camera, two ESP32 boards and a brushless motor hold the ball, and move it along sine waves or after a hand or the phone app ([measured flights](modules/m3-control-firmware/README.md)). All five modules have code and stand-alone tests. Open: the bench and rig tests of M1 and M2, the game on the rig, the integration tests, and the freeze of the message contract (1.2.0, proposed).

## Project overview

A 40 mm ping-pong ball is suspended in a transparent vertical tube approximately 1 m long using controlled airflow. A camera estimates the ball height, a control board computes the requested blower speed, and a separate blower controller regulates speed and enforces safety. The modes are hold, sine wave, asymmetric wave and obstacle game. A browser dashboard provides live parameters and plots; a 3D digital twin visualizes the rig.

## System architecture

```mermaid
flowchart LR
  M2["M2 · Vision"] -->|height · serial| M3["M3 · Control"]
  M3 -->|fan_cmd · serial| M1["M1 · Blower control"]
  M1 -->|fan_state · serial| M3
  M4["M4 · Motion / Model / Twin"] -->|target_points · UDP| M3
  M2 -->|height · UDP| M5["M5 · Gateway / Dashboard / Game"]
  M3 -->|status · UDP| M5
  M4 -->|model_height · UDP| M5
  M5 -->|command · UDP| M2
  M5 -->|command · UDP| M3
  M5 -->|command · UDP| M4
  M5 <-->|game_in / game_out · serial| M3
  M5 <-->|WebSocket| B["Browser"]
```

The essential real-time chain is M2 → M3 → M1. Network loss should not interrupt the local control loop; M3 holds its last target. A missing new real height for 200 ms causes M3 to command the blowers off; M1 shuts off its outputs after 100 ms without a new valid fan command. Hardware watchdog and emergency stop provide additional independent safety paths. These are design requirements; what has been verified is in the reports of M1 and M3.

The rig of December 2026 differs from the diagram in two points. Its motor has no speed signal, so the speed fields carry a throttle ([M1](modules/m1-blower-control/README.md), "Brushless motor"). Its control board has no Wi-Fi: it is connected to the laptop by USB, and the programs in [scripts/rig](scripts/rig/) pass the targets on.

## Modules and teams

| Module | Responsibility | Stack | Team |
| --- | --- | --- | --- |
| [M1](modules/m1-blower-control/) | Blower speed loop, limits, faults, characterization | C, C++, PlatformIO | Efe, Ümit, Ömer, Hamdi |
| [M2](modules/m2-vision-estimation/) | Detection, calibration, height and velocity estimation | C++, OpenCV | Ömer, Hamdi, Rüya, Yusuf Batuhan |
| [M3](modules/m3-control-firmware/) | Height PID, state machine, target buffer, HIL | C, C++, PlatformIO | Rüya, Yusuf Batuhan, Adem, Umutcan |
| [M4](modules/m4-motion-model-twin/) | Trajectories, plant fitting, digital twin | C++, raylib, WebAssembly | Adem, Umutcan, Mustafa, Mert |
| [M5](modules/m5-gateway-dashboard-game/) | Message contract, gateway, logging, dashboard, game | C, WebAssembly, C++ | Mustafa, Mert, Efe, Ümit |

## Repository guide

```text
Ultrasonik/
├── modules/                 # Five independent functional modules
├── shared/contract/         # Versioned interfaces, codecs and test vectors (M5)
├── hardware/                # Physical platform, BOM, wiring and H1–H9 checks
├── tests/integration/       # Cross-module and complete-system tests
├── scripts/rig/             # Starts the camera, the recording and the bridge at the rig
├── config/                  # Shared example environment settings
├── docs/                    # Project documents, decisions and meeting notes
├── .github/                 # Issue/PR templates and CI workflows
├── CONTRIBUTING.md          # Team development workflow
└── README.md
```

Each module has its own README, source area, tests, stand-ins, configuration and evidence directory. Firmware projects keep their PlatformIO configuration at their own project root.

**Dependency rule:** No module imports another module's implementation or needs another running module for its stand-alone tests. The shared message contract is the only common code/interface dependency; mock partners and synthetic data belong to the module under test. Hardware is a platform, not a sixth module. M1 characterization data and M4 model parameters are offline handoffs; synthetic/default data allow parallel development.

## Getting started

After receiving repository access:
```bash
git clone https://github.com/GTU-Ultrasonik/Ultrasonik.git
cd Ultrasonik
git switch main
git pull --ff-only
git switch -c feat/m2-example
```
Replace the example branch with your assigned task. Read the relevant module README and [CONTRIBUTING.md](CONTRIBUTING.md) before writing code.

Needed: CMake 3.25+, a C/C++ compiler (gcc, or MinGW-w64 on Windows) and Ninja; clang with `wasm-ld` for the dashboard and the browser twin; OpenCV for M2; PlatformIO for the firmware; a current Chrome or Firefox. Each module README lists what it needs. Use configuration files for camera indexes, serial ports and network settings; use portable paths and monotonic clocks. Windows and Linux are both required.

One command builds a module and runs its tests. Run it in the folder of M1, M2, M3 or M4, and in the root folder for the contract and M5:
```bash
cmake --workflow --preset default
```

At the rig (Ubuntu laptop with the camera and the control board on USB, M2 built and calibrated):
```bash
scripts/rig/install_rig.sh    # once
scripts/rig/start_rig.sh      # camera, recording and hand mode; the head of the file lists the other modes
```
The motor starts only with the BOOT button on the control board.

## Testing and evidence

Every module has 13 requirements in the project documentation. Use IDs R1.1–R5.13 and matching T identifiers in issues, tests, commits/PRs and reports. Hardware checks H1–H9 and integration tests are tracked separately.

| Level | Meaning | Evidence |
| --- | --- | --- |
| S | Stand-alone, no other module or rig; own MCU allowed | Unit tests, synthetic data, simulation, HIL where applicable |
| B | Bench test with own hardware/instrument | Measured values, instrument logs and plots |
| R | Full rig / real module integration | System measurements and demo evidence |

Each module must provide one documented test command and a report containing requirement ID, expected limit, actual value, pass/fail and relevant plots. Record environment, commit, test data and whether results are simulated or measured. CI runs the software tests for pull requests; physical bench/rig results are collected separately.

## Project milestones

- December 2026: stand-alone module demonstrations (S tests).
- January 14, 2027: final integrated project demonstration (moved from December 30, 2026).

See the November 2026 [Project and Module Documentation](docs/project-documentation/Ultrasonik_Project_and_Module_Documentation.pdf) (38 pages), especially sections 2, 4–9 and 10–11, for authoritative requirements and provisional thresholds. It names Python, TypeScript and Three.js in several places; the modules have been written in C and C++ since then, and the table above is current.

## Contributing

Use task-specific branches, small commits, pull requests and peer review. Do not silently change the protocol or safety limits. See [CONTRIBUTING.md](CONTRIBUTING.md). Repository structure is a team convention, not a change to the five-module design.

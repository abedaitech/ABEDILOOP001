# ABEDILOOP Challenge

ABEDILOOP is a two-player wireloop challenge project built around an ESP32-based game flow and a browser dashboard.

## Project Overview

This repository contains the game firmware and the web dashboard used to run and monitor the challenge:

- `ABEDILOOP_Wireloop_Game/ABEDILOOP_Wireloop_Game.ino` — ESP32 firmware for the challenge
- `ABEDILOOP_Wireloop_Game/data/index.html` — scoreboard and dashboard UI
- `ABEDILOOP_Wireloop_Game/partitions.csv` — partition layout for the firmware build
- `instructions/` — challenge instruction materials

## Features

- Two-player name registration
- Difficulty selection
- Live scoreboard and remaining-time display
- Touch counters and position tracking
- Sound controls and winner popup UI
- CSV result export at the end of a game

## Repository Notes

- The 3D design files are intentionally excluded from this repository.
- A `.gitignore` file keeps the `3D/` directory out of version control.

## Quick Start

1. Open the Arduino sketch in `ABEDILOOP_Wireloop_Game/ABEDILOOP_Wireloop_Game.ino`.
2. Upload the firmware to your ESP32 device.
3. Open the dashboard HTML file from `ABEDILOOP_Wireloop_Game/data/index.html` in a browser.
4. Register both players and start the challenge.

## Status

This repository is prepared for GitHub hosting and version tracking.

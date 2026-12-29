#!/bin/bash
# Builds Wave Lanes completely: code, screens, both MPC generations and the strict check.
# Run it with the project inside the MPC Plugin SDK 1.2 (plugins/WaveLanes).
set -e; cd "$(dirname "$0")"; mkdir -p build
python3 ../../tools/build.py . --target native > build/native.log 2>&1 || { tail -40 build/native.log; exit 1; }   # writes build/params.json
python3 skin/build_skins.py --sdk ../..
python3 ../../tools/build.py . > build/build.log 2>&1 || { tail -40 build/build.log; exit 1; }
python3 ../../tools/validate.py --strict "build/ECHOSCAPE - VST - Wave Lanes" | grep -E "WARN|ERROR|errors"

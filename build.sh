#!/bin/sh
# Builds the release version of Quad Commander (Linux/macOS).
set -e
cd "$(dirname "$0")"
cmake --preset release
cmake --build --preset release
echo "Built: build/release/src/app/quadcommander"

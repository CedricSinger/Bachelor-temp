#!/bin/bash
# Abhängigkeiten für Ubuntu (getestet mit 26.04, siehe .github/workflows/ubuntu.yml)
#   git:      CMake holt libosmium und protozero beim Konfigurieren (FetchContent)
#   Boost:    nur Header (Beast/Asio) für den Server

set -e

echo "Installing dependencies..."

sudo apt-get update
sudo apt-get install -y \
    build-essential \
    cmake \
    git \
    libboost-dev \
    nlohmann-json3-dev \
    zlib1g-dev

echo ""
echo "Dependencies installed!"

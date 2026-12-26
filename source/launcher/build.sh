#!/bin/sh
# Needs gcc-mingw-w64-x86-64. Writes PlayWizard101.exe next to this file.
cd "$(dirname "$0")" && x86_64-w64-mingw32-gcc -std=gnu11 -O2 -s -Wall -Wextra -Wno-format-truncation -mwindows -static \
  -Wl,--no-insert-timestamp -o PlayWizard101.exe playwizard101.c -lws2_32 -lgdi32

#pragma once

// Pictures from src/image and fonts from src/font, compiled into the executable by CMake.
// Returns the bytes of that file name (e.g. "core_alive.png"), or nullptr if it was not embedded.
const unsigned char* findEmbeddedFile(const char* file, int& size);

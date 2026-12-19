#pragma once

// Pictures from src/image, compiled into the executable by CMake.
// Returns the PNG bytes of that file name (e.g. "core_alive.png"), or nullptr if it was not embedded.
const unsigned char* findEmbeddedImage(const char* file, int& size);

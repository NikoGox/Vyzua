// Memoria compartida entre VyzuaShell.dll (Explorador) y Vyzua.exe --thumb.
#pragma once
#include <cstdint>

struct ThumbHeader {
    uint32_t ready;   // kThumbReady cuando los pixeles estan completos
    uint32_t pad[3];
    // despues: px * px * 4 bytes, BGRA premultiplicado, de arriba abajo
};
constexpr uint32_t kThumbReady = 0x56495A31;
constexpr int kThumbMax = 2048;

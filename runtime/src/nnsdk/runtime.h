#pragma once
// Servicios internos de libnnsdk.so compartidos entre módulos (os, libc…).

#include "nnsdk/host.h"

namespace nnsdk {

const NnsdkHost& host();

// Cada hilo nuevo del juego avisa al loader (pila alternativa para el crash handler).
void on_thread_start();

// Docked mode (oe.cpp): <datos>/dock_mode when the game started. The game thinks it's on the dock (TV output, a
// controller instead of the handheld): its own docked resolution, about twice the pixels.
bool docked();

// The aspect ratio the game is shown at (Settings → Display → Aspect ratio) as it started, width over height; 0 for the
// game's own 16:9. Stretch is the screen's shape.
float display_shape();

}  // namespace nnsdk

#pragma once
// No fork()/waitpid() on Windows. This header exists so unrelated TUs parse; the one
// TU that actually supervises children (src/runner/window.cpp) has a real Windows
// branch and does not rely on anything here.
#include "../../win_posix.hpp"

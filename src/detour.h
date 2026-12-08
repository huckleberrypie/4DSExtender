// A minimal x86 function detour: the first few instructions of the target are
// moved to a trampoline that ends in a jump back, and the target starts with a
// jump to the replacement. The replacement can call the original through the
// returned trampoline pointer.

#pragma once

#include <windows.h>

namespace m4w {

// Returns false (and changes nothing) if the target's prologue cannot be
// decoded far enough to make room for the jump.
bool InstallDetour(void *target, void *replacement, void **original);
void RemoveDetour(void *target);
void RemoveAllDetours();

} // namespace m4w

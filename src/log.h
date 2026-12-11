// The mod's log: one file next to the .asi, flushed line by line, so a crash
// still leaves the last thing that happened on disk. The .ini next to the .asi
// turns it off (`[4DSEnhancer] writelog = 0`); everything below is a no-op then.

#pragma once

#include <windows.h>

namespace m4w {

void LogInit(HMODULE module);
void LogShutdown();
void Logf(const char *format, ...);

// True when writelog is on. The profiler does nothing when it is off, so a
// game with the log switched off pays no timing at all.
bool LogEnabled();

// Logs once per unique message, to keep a per-vertex warning from filling the
// file at 60 frames a second. Compares the formatted text.
void LogOnce(const char *format, ...);

} // namespace m4w

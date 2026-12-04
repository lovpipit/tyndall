#pragma once

// Raises the calling thread's priority (the instrument's helper threads): time-critical on
// Windows, the user-interactive class on macOS.
void gssRaiseCurrentThreadPriority();

// macOS: makes the calling thread a real-time thread (the time-constraint policy, as a host's
// audio thread is), which a thread has to be before it may join an audio workgroup
// (HelperWorkgroup.h). `blockSeconds`: the length of the host's block, the time the thread's
// work is due in. False where the system refuses, and everywhere else (nothing is done there).
bool gssMakeCurrentThreadRealtime (double blockSeconds);

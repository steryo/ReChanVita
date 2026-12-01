#pragma once

// PS Vita platform setup: data folder, clocks, memory reporting.
// Every function is a no-op stub off Vita, so callers need no #ifs.
namespace vitaplatform {

// First thing in main(), before anything opens a file or starts a thread:
// creates ux0:data/rechan, makes it the working directory (newlib starts in
// the read-only app0:), installs the shipped pc/ folder, requests clocks.
// Returns false if the data folder could not be set up.
bool Init();

// After Log::Init: writes what Init did (clocks granted, data folder, memory).
void LogStartup();

// Main thread, once per frame: samples memory, logs a report every ~2 s.
void ServicePerfLog();

} // namespace vitaplatform

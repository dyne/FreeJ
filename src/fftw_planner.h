#pragma once

#include <mutex>

// FFTW execution on distinct plans is thread-safe. Every native plan owner
// shares this lock while creating or destroying its plans.
std::mutex &fftw_planner_mutex();

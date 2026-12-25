// Public umbrella header. Link lat::trace to include session-only metrics.
#pragma once
#include "clock.hpp"
#include "compiler.hpp"
#include "cpu.hpp"
#include "cpu_reservation.hpp"
#include "histogram.hpp"
#include "overhead.hpp"
#include "report.hpp"
#include "measurements.hpp"
#include "timeline.hpp"
#include "scope.hpp"
#include "bench.hpp"
#include "rate.hpp"
#ifdef LAT_TRACE_SCOPES
#include "metrics.hpp"
#include "counters.hpp"
#include "sampling.hpp"
#endif
#include "timeseries.hpp"

# Understanding a capture

MT2 Profiler records local measurements. It does not change game speed, simulation rules, process priority or other running applications.

## Native sections

The experimental Framework service supplies named scopes around native updates and subscribed work. Each section retains its producer's mod ID. Inclusive time contains child sections; exclusive time, shown as self time, excludes them. Do not add overlapping inclusive rows together.

Only instrumented work appears as its own section. The profiler cannot discover arbitrary native functions or reconstruct a call stack. A mod must provide instrumentation before its internal work can be attributed to named sections.

Native mode reports wall time. Thread CPU is not supplied by this feed and is unavailable. Wall time alone cannot identify scheduler states, a blocking function or the cause of a delay. Update intervals are not rendered FPS.

## Fallback measurements

Without the experimental service, the compatible fallback measures the interval between successive Framework update callbacks. That interval includes game work, mod work, scheduling and measurement overhead. It is not the duration of the Framework callback itself.

Fallback thread CPU comes from kernel and user time on the same game thread. Failures remain explicit. A present native service that fails identity or version validation is an error; it does not silently switch to another loader or fabricate samples.

## Bounds and incomplete data

One capture stops after 60 seconds or 4096 updates, at an update boundary. If the game stops delivering updates, it cannot acknowledge that boundary until updates resume.

The recorder retains up to 256 tree nodes, 4096 frame interval values and a 2048-event raw prefix. Aggregates can continue after raw retention fills. Exported raw events may therefore cover less of the capture than the aggregate tables. Producer transport drops and export-retention drops are separate counters.

Sequence gaps, mismatched epochs and unbalanced scopes remain visible. Costs from an incomplete frame are excluded, and incomplete frames are counted separately. Later complete frames can still contribute. Intervals are retained between adjacent complete frames.

Exports have a 1 MiB ceiling. Writing happens on a worker after recording stops. Files are created once, never overwritten, and read back before success is shown. If export fails, the in-memory recording remains available and the original error is shown.

## Compare like with like

Keep the world, game and mod versions, game speed, player count and workload comparable. Other running programs can affect the result. Report comparisons describe changes; they do not establish their cause.

Record whether the world was paused. A paused update measurement does not establish the performance of active simulation, multiplayer transport under load, or a larger world.

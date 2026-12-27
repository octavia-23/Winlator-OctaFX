# Frame generation regression tests

Run from the repository root with Python 3.10+, JDK 17+ and g++ on PATH. Set ANDROID_HOME to the SDK containing NDK 29 or VULKAN_HEADERS to a directory containing vulkan and vk_video. Run the tests only on a trusted checkout because the harness compiles repository code.

    python tests/framegen/run.py

This compiles the production scalar motion functions, frame generation and color conversion paths, presentation accounting and Java HUD formatter. The desktop harness substitutes deterministic Vulkan, hardware-buffer and poll calls. It removes Android dependencies and mutex guards for single-thread simulation. It cannot validate GPU behavior or thread safety.

The optional ARM64 test needs the Android NDK plus the Python packages unicorn and pyelftools.

    python tests/framegen/arm64.py

This runs the NDK-compiled motion math, including the NEON fast path, on an emulated ARM64 CPU. It checks known translations on an odd-width texture with padded rows. It does not load Android or exercise the app's worker pool.

## Device follow-up

Use the modern HUD with DisplayX. Test FG off, GPU and CPU on a repeatable pan. Compare a 30 FPS source at 60 Hz with a 60 FPS source at 60 Hz. The HUD shows incoming requests per second, observed presentation fence signals per second, synthetic signals per second, mean generation work time and skipped requests or attempts in the sample. A dash indicates an unavailable rate. Check the first sample after toggling the HUD, an overloaded scene and window switches against an independent trace. A presentation signal does not prove that every transaction produced a distinct visible image.

Stress resize, pause, resume, and alternating modes with Vulkan validation enabled where supported. Check for repeated waits, incorrect colors, growing FD counts and artifacts. Separate real-device performance measurements from these regression tests.

package boxedwine.org;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.Arrays;
import java.util.Comparator;
import java.util.List;
import java.util.Vector;
import java.util.concurrent.TimeUnit;
import java.util.stream.Collectors;
import java.util.stream.Stream;

public class RunnerTests {
    private static void check(boolean value, String message) {
        if (!value) throw new AssertionError(message);
    }

    private static void checkOutputLimits(int lineLength) {
        // Generate 128 MiB without storing it. This test runs with a 32 MiB heap.
        InputStream input = new InputStream() {
            long remaining = 128L * 1024 * 1024;
            int suffix;
            final byte[] tail = "\nscript: success\r\nlast line".getBytes(StandardCharsets.UTF_8);
            public int read() {
                if (remaining > 0) {
                    remaining--;
                    return lineLength != 0 && remaining % lineLength == 0 ? '\n' : 'x';
                }
                return suffix < tail.length ? tail[suffix++] : -1;
            }
            public int read(byte[] b, int off, int len) {
                int count = 0;
                while (count < len) {
                    int value = read();
                    if (value == -1) break;
                    b[off + count++] = (byte)value;
                }
                return count == 0 ? -1 : count;
            }
        };
        StreamGobbler gobbler = new StreamGobbler(input, "flood");
        gobbler.run();
        check(gobbler.failure == null, "flood failed: " + gobbler.failure);
        check(gobbler.scriptFinished, "lost success marker after output flood");
        Vector<String> lines = gobbler.getLines();
        check(lines.firstElement().startsWith("Output limited:"), "missing truncation notice");
        check(lines.lastElement().equals("last line"), "lost unterminated final line");
        check(lines.size() <= StreamGobbler.MAX_LINES + 1, "unbounded line count");
        int chars = 0;
        for (String line : lines) chars += line.length() + 1;
        check(chars <= StreamGobbler.MAX_CHARS + 200, "unbounded text storage");
    }

    private static java.util.Properties readProperties(Path path) throws IOException {
        java.util.Properties values = new java.util.Properties();
        try (java.io.Reader reader = Files.newBufferedReader(path, StandardCharsets.UTF_8)) {
            values.load(reader);
        }
        return values;
    }

    private static void checkRetryReports(Path root, Path jar) throws Exception {
        Path failed = fixture(root, "retry-report-failed");
        run(failed, jar, failed.resolve("missing-executable"), 1);
        Path report;
        try (Stream<Path> runs = Files.list(failed.resolve("automation-results"))) {
            report = runs.findFirst().get();
        }
        java.util.Properties manifest = readProperties(report.resolve("run.properties"));
        check(manifest.getProperty("cases").equals("1") && manifest.getProperty("case.0").equals("app"), "report lost planned cases");
        check(manifest.getProperty("executable").endsWith("missing-executable"), "report lost executable");
        String tag = System.getenv("BUILD_TAG");
        check(manifest.getProperty("buildTag").equals(tag == null ? "" : tag), "report lost build identity");
        java.util.Properties progress = readProperties(report.resolve("app/case.properties"));
        check(progress.getProperty("attempts").equals("3") && progress.getProperty("status").equals("failed"), "report lost exhausted attempts");
        Path app = report.resolve("app");
        RetryReport.progress(app, 2, "incomplete");
        check(readProperties(app.resolve("case.properties")).getProperty("status").equals("incomplete"), "aborted report looks complete");
        RetryReport.progress(app, 2, "passed");
        progress = readProperties(app.resolve("case.properties"));
        check(progress.getProperty("attempts").equals("2") && progress.getProperty("status").equals("passed"), "report lost recovered retry");
        check(!Files.exists(app.resolve("case.properties.tmp")), "report left temporary progress");
    }

    private static void checkLineEndings() {
        byte[] text = "one\rtwo\r\n\nscript: success\nlast".getBytes(StandardCharsets.UTF_8);
        StreamGobbler gobbler = new StreamGobbler(new ByteArrayInputStream(text), "endings");
        gobbler.run();
        check(gobbler.getLines().equals(new Vector<>(Arrays.asList("one", "two", "", "script: success", "last"))), "line ending handling");
        check(gobbler.scriptFinished, "success marker missing");
        StreamGobbler prefix = new StreamGobbler(new ByteArrayInputStream("script: success extra".getBytes(StandardCharsets.UTF_8)), "prefix");
        prefix.run();
        check(!prefix.scriptFinished, "accepted a partial success marker");
        for (String marker : Arrays.asList("script: success.  Setting exit code to 111", "script finished: success")) {
            StreamGobbler nativeOutput = new StreamGobbler(new ByteArrayInputStream(marker.getBytes(StandardCharsets.UTF_8)), "native");
            nativeOutput.run();
            check(nativeOutput.scriptFinished, "missed native recorder success marker: " + marker);
        }
    }

    private static void checkReaderFailures() {
        for (Throwable failure : Arrays.asList(new IOException("injected read failure"),
                new IllegalStateException("injected runtime failure"), new OutOfMemoryError("injected OOM"))) {
            InputStream input = new InputStream() {
                public int read() throws IOException {
                    if (failure instanceof IOException) throw (IOException)failure;
                    if (failure instanceof RuntimeException) throw (RuntimeException)failure;
                    throw (Error)failure;
                }
            };
            StreamGobbler gobbler = new StreamGobbler(input, "broken");
            gobbler.run();
            check(gobbler.failure == failure, "reader failure was hidden");
        }
    }

    private static Path fixture(Path root, String name) throws IOException {
        Path dir = Files.createDirectory(root.resolve(name));
        Path app = Files.createDirectories(dir.resolve("scripts/app/files")).getParent();
        Files.write(app.resolve("Play.txt"), Arrays.asList("/files", "fake.exe"), StandardCharsets.UTF_8);
        return dir;
    }

    private static String run(Path fixture, Path jar, Path executable, int expected, String... options) throws Exception {
        return runWithExtra(fixture, jar, executable, expected, java.util.Collections.emptyList(), options);
    }

    private static String runWithExtra(Path fixture, Path jar, Path executable, int expected, List<String> extra, String... options) throws Exception {
        return runWithJvm(fixture, jar, executable, expected, java.util.Collections.emptyList(), extra, options);
    }

    private static String runWithJvm(Path fixture, Path jar, Path executable, int expected, List<String> jvm, List<String> extra, String... options) throws Exception {
        Path log = fixture.resolve("runner.log");
        String java = Paths.get(System.getProperty("java.home"), "bin", "java").toString();
        List<String> command = new java.util.ArrayList<>(Arrays.asList(java, "-Xmx32m", "-Dboxedwine.runner.timeout.seconds=1"));
        command.addAll(jvm);
        command.addAll(Arrays.asList("-jar", jar.toString()));
        command.addAll(Arrays.asList(options));
        command.addAll(Arrays.asList(fixture.resolve("unused.zip").toString(), fixture.resolve("scripts").toString(), executable.toString()));
        command.addAll(extra);
        Process process = new ProcessBuilder(command)
                .directory(fixture.toFile()).redirectErrorStream(true).redirectOutput(log.toFile()).start();
        try {
            check(process.waitFor(20, TimeUnit.SECONDS), "runner hung: " + fixture);
            String output = new String(Files.readAllBytes(log), StandardCharsets.UTF_8);
            check(process.exitValue() == expected, "wrong exit code " + process.exitValue() + ": " + output);
            return output;
        } finally {
            if (process.isAlive()) process.destroyForcibly();
        }
    }

    private static void checkProcesses(Path root, Path jar) throws Exception {
        Path missing = fixture(root, "missing-executable");
        String output = run(missing, jar, missing.resolve("nonexistent"), 1);
        check(output.contains("FAILED app"), "missing executable was not reported");
        check(output.split("RETRY  app", -1).length == 3, "expected three attempts");

        Path single = fixture(root, "single-attempt");
        output = run(single, jar, single.resolve("nonexistent"), 1, "-attempts", "1");
        check(output.contains("FAILED app") && !output.contains("RETRY  app"), "single attempt hid the failure or retried");
        try (Stream<Path> runs = Files.list(single.resolve("automation-results"))) {
            Path appResults = runs.findFirst().get().resolve("app");
            check(Files.isRegularFile(appResults.resolve("attempt-1/play/result.properties")), "single attempt lost diagnostics");
            try (Stream<Path> attempts = Files.list(appResults)) {
                check(attempts.filter(Files::isDirectory).count() == 1, "single attempt created retry diagnostics");
            }
        }
        for (String invalid : Arrays.asList("0", "-1", "invalid", "2147483648")) {
            output = run(single, jar, single.resolve("nonexistent"), 1, "-attempts", invalid);
            check(output.contains("Invalid attempt count"), "invalid attempt count accepted: " + invalid);
        }
        if (File.separatorChar != '/') return;

        // An unchecked Files.copy failure previously disappeared in an ignored Future.
        Path broken = fixture(root, "worker-exception");
        Files.createSymbolicLink(broken.resolve("scripts/app/files/broken-link"), Paths.get("does-not-exist"));
        output = run(broken, jar, Paths.get("/bin/true"), 1);
        check(output.contains("Automation worker failed:"), "worker exception was swallowed");

        Path ok = fixture(root, "success");
        Path executable = root.resolve("fake-boxedwine");
        Files.write(executable, Arrays.asList("#!/bin/sh", "echo 'script: success'", "exit 111"), StandardCharsets.UTF_8);
        check(executable.toFile().setExecutable(true), "cannot make fake child executable");
        output = run(ok, jar, executable, 0);
        check(output.contains("OK     app"), "successful child failed");

        Path profiles = fixture(root, "profile-options");
        Path app = profiles.resolve("scripts/app");
        Files.write(app.resolve("automation.properties"), Arrays.asList("graphics=opengl"), StandardCharsets.UTF_8);
        Path fallback = Files.createDirectories(app.resolve("profiles/native-asahi/play"));
        Files.write(fallback.resolve("script.txt"), Arrays.asList("DONE"), StandardCharsets.UTF_8);
        output = run(profiles, jar, executable, 0, "-graphics-profile", "native-metal,native-asahi");
        check(output.contains("OK     app"), "profile list failed through command line");
        try (Stream<Path> runs = Files.list(profiles.resolve("automation-results"))) {
            Path command = runs.findFirst().get().resolve("app/attempt-1/play/command.txt");
            check(new String(Files.readAllBytes(command), StandardCharsets.UTF_8).contains("profiles/native-asahi/play"), "child used wrong fallback recording");
        }
        for (String invalid : Arrays.asList("native-metal,", ",native-asahi", "native-metal,,native-asahi", "native-metal,../outside")) {
            output = run(profiles, jar, executable, 1, "-graphics-profile", invalid);
            check(output.contains("Invalid graphics profile"), "invalid profile list accepted: " + invalid);
        }

        Path vulkan = fixture(root, "vulkan-options");
        Path vulkanApp = vulkan.resolve("scripts/app");
        Files.write(vulkanApp.resolve("automation.properties"), Arrays.asList("graphics=vulkan"), StandardCharsets.UTF_8);
        Path vulkanProfile = Files.createDirectories(vulkanApp.resolve("profiles/native-nvidia/play"));
        Files.write(vulkanProfile.resolve("script.txt"), Arrays.asList("DONE"), StandardCharsets.UTF_8);
        Path gdiRegistry = vulkan.resolve("gdi.reg");
        Files.write(gdiRegistry, Arrays.asList("GDI settings must not reach Vulkan apps"), StandardCharsets.UTF_8);
        // Check during the child process: a successful run removes its writable root.
        Files.write(executable, Arrays.asList("#!/bin/sh",
                "test ! -f '" + vulkanApp.resolve("root").resolve(PrepareFilesystem.USER_REG) + "' || exit 1",
                "echo 'script: success'", "exit 111"), StandardCharsets.UTF_8);
        output = runWithExtra(vulkan, jar, executable, 0, Arrays.asList("-nosound", "-novideo", "-hideWindow"), "-user-reg", gdiRegistry.toString());
        check(output.contains("OK     app"), "Vulkan profile did not run");
        try (Stream<Path> runs = Files.list(vulkan.resolve("automation-results"))) {
            Path command = runs.findFirst().get().resolve("app/attempt-1/play/command.txt");
            String arguments = new String(Files.readAllBytes(command), StandardCharsets.UTF_8);
            check(arguments.contains("profiles/native-nvidia/play"), "Vulkan used wrong recording");
            check(arguments.split("-hideWindow", -1).length == 2 && !arguments.contains("-novideo"), "Vulkan did not use one hidden native window option");
            check(arguments.contains("-nosound"), "Vulkan lost an unrelated runtime option");
        }

        Path retry = fixture(root, "retries");
        Path count = retry.resolve("attempts");
        Files.write(executable, Arrays.asList("#!/bin/sh", "echo attempt >> '" + count + "'", "exit 1"), StandardCharsets.UTF_8);
        output = run(retry, jar, executable, 1);
        check(Files.readAllLines(count).size() == 3, "child was not run three times");

        Path recovered = fixture(root, "retry-success");
        Files.write(executable, Arrays.asList("#!/bin/sh", "if [ ! -e tried ]; then",
                "touch tried", "echo 'first attempt fault'", "echo crop > failed.bmp",
                "echo desktop > failed-screen.bmp", "exit 2", "fi", "echo 'script: success'", "exit 111"),
                StandardCharsets.UTF_8);
        Path noRecovery = fixture(root, "retry-disabled");
        output = run(noRecovery, jar, executable, 1, "-attempts", "1");
        check(output.contains("first attempt fault") && output.contains("FAILED app")
                && !output.contains("RETRY  app") && !output.contains("OK     app"),
                "single attempt recovered a deliberately flaky child");
        output = run(recovered, jar, executable, 0);
        Path diagnostics;
        try (Stream<Path> runs = Files.list(recovered.resolve("automation-results"))) {
            diagnostics = runs.findFirst().get().resolve("app");
        }
        java.util.Properties recoveredReport = readProperties(diagnostics.resolve("case.properties"));
        check(recoveredReport.getProperty("attempts").equals("2") && recoveredReport.getProperty("status").equals("passed"), "recovered run report incorrect");
        Path first = diagnostics.resolve("attempt-1/play");
        Path second = diagnostics.resolve("attempt-2/play");
        check(Files.readAllLines(first.resolve("console.log")).contains("first attempt fault"), "retry lost failure log");
        check(Files.readAllLines(first.resolve("result.properties")).contains("exitCode=2"), "retry lost failure result");
        check(Files.isRegularFile(first.resolve("failed.bmp")), "retry lost failed crop");
        check(Files.isRegularFile(first.resolve("failed-screen.bmp")), "retry lost desktop screenshot");
        check(Files.readAllLines(second.resolve("console.log")).contains("script: success"), "missing successful retry log");
        check(!Files.exists(second.resolve("failed.bmp")), "successful retry inherited stale screenshot");
        run(recovered, jar, executable, 0);
        try (Stream<Path> runs = Files.list(recovered.resolve("automation-results"))) {
            check(runs.count() == 2, "later runner invocation overwrote earlier diagnostics");
        }

        Path timeout = fixture(root, "timeout");
        Path childPids = timeout.resolve("children");
        Files.write(executable, Arrays.asList("#!/bin/sh", "echo $$ >> '" + childPids + "'", "exec sleep 60"), StandardCharsets.UTF_8);
        output = run(timeout, jar, executable, 1);
        check(output.contains("after 1 seconds"), "child timeout did not fire");
        for (String pid : Files.readAllLines(childPids)) {
            Process probe = new ProcessBuilder("kill", "-0", pid).redirectErrorStream(true).start();
            check(probe.waitFor() != 0, "timed-out child is still alive: " + pid);
        }
    }

    private static void checkUnsupportedProfiles(Path root, Path jar) throws Exception {
        Path fixture = fixture(root, "unsupported-profile");
        Path app = fixture.resolve("scripts/app");
        Path marker = Files.createDirectories(app.resolve("root")).resolve("preserve.txt");
        Files.write(marker, Arrays.asList("existing writable root"), StandardCharsets.UTF_8);
        Path fallback = Files.createDirectories(app.resolve("profiles/native-asahi/play"));
        Files.write(fallback.resolve("script.txt"), Arrays.asList("DONE"), StandardCharsets.UTF_8);
        Path settings = app.resolve("automation.properties");
        String reason = "Requires D3D10 feature level 10_0; driver exposes 9_3";
        Files.write(settings, Arrays.asList("graphics=opengl", "unsupported.native-metal=" + reason), StandardCharsets.UTF_8);
        // A nonexistent executable proves a skipped case never attempts launch,
        // even when a shared fallback recording exists.
        String output = run(fixture, jar, fixture.resolve("nonexistent"), 0,
                "-graphics-profile", "native-metal,native-asahi");
        check(output.contains("SKIP   app (native-metal): " + reason), "missing explicit skip reason");
        check(!output.contains("OK     app") && !output.contains("RETRY  app"), "skip reported as pass or retry");
        check(Files.readAllLines(marker).equals(Arrays.asList("existing writable root")), "skip removed existing root");
        try (Stream<Path> runs = Files.list(fixture.resolve("automation-results"))) {
            Path attempt = runs.findFirst().get().resolve("app/attempt-1");
            check(readProperties(attempt.getParent().resolve("case.properties")).getProperty("status").equals("skipped"), "skip missing from retry report");
            java.util.Properties diagnostic = new java.util.Properties();
            try (java.io.Reader reader = Files.newBufferedReader(attempt.resolve("result.properties"), StandardCharsets.UTF_8)) {
                diagnostic.load(reader);
            }
            check("skipped".equals(diagnostic.getProperty("status")), "missing skipped status");
            check(fixture.resolve("nonexistent").toString().equals(diagnostic.getProperty("executable")),
                    "skip diagnostic lost the configured executable");
            check("native-metal".equals(diagnostic.getProperty("graphicsProfile")), "wrong skipped profile");
            check(reason.equals(diagnostic.getProperty("reason")), "skip diagnostic lost reason");
            check(!diagnostic.containsKey("exitCode") && !Files.exists(attempt.resolve("play")), "skip fabricated a phase result");
        }
        Main.graphicsProfile = "native-asahi,native-metal";
        check(Main.recordingDirectory(app.toString(), "play", Main.appSettings(app.toString()))
                .equals("profiles/native-asahi/play"), "later exclusion overrode a qualified preferred profile");
        Main.graphicsProfile = "native-missing,native-metal,native-asahi";
        check(Main.recordingProfile(app.toString(), Main.appSettings(app.toString())).equals("native-metal"),
                "missing preferred profile bypassed an explicit fallback limitation");
        Main.graphicsProfile = "native-nvidia";

        for (String invalid : Arrays.asList("unsupported.native-metal=", "unsupported.native-metal=   ",
                "unsupported.../outside=invalid", "unsupported.native-metal=first\\nsecond",
                "unsupported.native-asahi=conflicts with recordings")) {
            Files.write(settings, Arrays.asList("graphics=opengl", invalid), StandardCharsets.UTF_8);
            try {
                Main.appSettings(app.toString());
                throw new AssertionError("accepted invalid unsupported profile: " + invalid);
            } catch (IOException expected) { }
        }
        Files.write(settings, Arrays.asList("graphics=gdi", "unsupported.native-metal=" + reason), StandardCharsets.UTF_8);
        try {
            Main.appSettings(app.toString());
            throw new AssertionError("GDI app accepted graphics exclusion");
        } catch (IOException expected) { }

        Files.write(settings, Arrays.asList("graphics=vulkan", "unsupported.native-metal=" + reason), StandardCharsets.UTF_8);
        output = run(fixture, jar, fixture.resolve("nonexistent"), 0, "-graphics-profile", "native-metal");
        check(output.contains("SKIP   app"), "Vulkan platform exclusion failed");

        Files.write(settings, Arrays.asList("graphics=opengl"), StandardCharsets.UTF_8);
        output = run(fixture, jar, fixture.resolve("nonexistent"), 1, "-graphics-profile", "native-metal");
        check(output.contains("FAILED app") && output.contains("No qualified native-metal recording"),
                "missing profile was silently skipped");
        check(!output.contains("SKIP   app"), "missing profile reported as unsupported");
    }

    private static void checkQueuedTestsAfterFailure(Path root, Path jar) throws Exception {
        if (File.separatorChar != '/') return;
        Path suite = Files.createDirectory(root.resolve("queued-after-failure"));
        Path events = suite.resolve("events");
        for (String name : Arrays.asList("a-fails", "b-passes", "c-passes")) {
            Path app = Files.createDirectories(suite.resolve("scripts/" + name + "/files")).getParent();
            Files.write(app.resolve("Play.txt"), Arrays.asList("/files", "fake.exe"), StandardCharsets.UTF_8);
        }
        Path executable = suite.resolve("fake-boxedwine");
        Files.write(executable, Arrays.asList("#!/bin/sh", "set -eu",
                "app=$(basename \"$PWD\")", "echo $app >> '" + events + "'",
                "if [ \"$app\" = a-fails ]; then exit 2; fi",
                "echo 'script: success'", "exit 111"), StandardCharsets.UTF_8);
        check(executable.toFile().setExecutable(true), "cannot make queued child executable");
        String output = runWithJvm(suite, jar, executable, 1,
                Arrays.asList("-XX:ActiveProcessorCount=1"), java.util.Collections.emptyList());
        check(Files.readAllLines(events).equals(Arrays.asList(
                "a-fails", "a-fails", "a-fails", "b-passes", "c-passes")),
                "failed app cancelled queued work or retried successful apps: " + output);
        check(output.contains("FAILED a-fails") && output.contains("OK     b-passes")
                && output.contains("OK     c-passes"), "missing queued app results: " + output);
    }

    private static void checkExclusiveTests(Path root, Path jar) throws Exception {
        if (File.separatorChar != '/') return;
        Path suite = Files.createDirectory(root.resolve("exclusive-scheduling"));
        Path state = Files.createDirectory(suite.resolve("state"));
        for (String name : Arrays.asList("a", "b", "exclusive", "z")) {
            Path app = Files.createDirectories(suite.resolve("scripts/" + name + "/files")).getParent();
            Files.write(app.resolve("Play.txt"), Arrays.asList("/files", "fake.exe"), StandardCharsets.UTF_8);
        }
        Path executable = suite.resolve("fake-boxedwine");
        Files.write(executable, Arrays.asList("#!/bin/sh", "set -eu",
                "app=$(basename \"$PWD\")", "cd '" + state + "'",
                "echo start-$app >> events",
                "if [ \"$app\" = exclusive ]; then",
                "  for other in a b z; do test ! -e active-$other || touch violation; done",
                "  touch active-exclusive", "  sleep 0.2", "  rm active-exclusive",
                "else",
                "  test ! -e active-exclusive || touch violation", "  touch active-$app",
                "  if [ \"$app\" = a ] || [ \"$app\" = b ]; then",
                "    touch started-$app", "    count=0",
                "    while [ ! -e started-a ] || [ ! -e started-b ]; do",
                "      count=$((count+1)); test $count -lt 200 || exit 3; sleep 0.01",
                "    done", "  fi", "  sleep 0.2", "  rm active-$app", "fi",
                "echo end-$app >> events",
                "if [ \"$app\" = exclusive ] && [ ! -e retried ]; then touch retried; exit 2; fi",
                "echo 'script: success'", "exit 111"), StandardCharsets.UTF_8);
        check(executable.toFile().setExecutable(true), "cannot make scheduling child executable");
        String output = runWithJvm(suite, jar, executable, 0,
                Arrays.asList("-XX:ActiveProcessorCount=2", "-Dboxedwine.runner.timeout.seconds=10"),
                java.util.Collections.emptyList(), "-exclusive-tests", "exclusive");
        check(!Files.exists(state.resolve("violation")), "exclusive child overlapped another app");
        check(output.contains("RETRY  exclusive") && !output.contains("RETRY  a") && !output.contains("RETRY  b")
                && !output.contains("RETRY  z"), "ordinary apps failed to run concurrently: " + output);
        List<String> events = Files.readAllLines(state.resolve("events"));
        check(events.size() == 10, "unexpected child attempts: " + events);
        int first = events.indexOf("start-exclusive"), last = events.lastIndexOf("end-exclusive");
        check(first > events.indexOf("end-a") && first > events.indexOf("end-b"), "exclusive started before earlier apps finished");
        check(events.indexOf("end-z") < first || events.indexOf("start-z") > last, "exclusive retries released their reservation");
        check(events.indexOf("start-a") < events.indexOf("end-b")
                && events.indexOf("start-b") < events.indexOf("end-a"), "ordinary apps were serialized");
        for (String invalid : Arrays.asList("", "exclusive,", "exclusive,exclusive", "../outside", "missing")) {
            output = run(suite, jar, executable, 1, "-exclusive-tests", invalid);
            check(output.contains("exclusive test"), "invalid exclusive list accepted: " + invalid);
            check(Files.readAllLines(state.resolve("events")).equals(events), "invalid option launched a child");
        }
    }

    public static void main(String[] args) throws Exception {
        checkOutputLimits(100);
        checkOutputLimits(4096);
        checkOutputLimits(0);
        checkLineEndings();
        checkReaderFailures();
        Path root = Files.createTempDirectory("boxedwine-runner-test-");
        try {
            Path gl = fixture(root, "graphics").resolve("scripts/app");
            Files.write(gl.resolve("automation.properties"), Arrays.asList("graphics=opengl", "overlay=files/game.zip"), StandardCharsets.UTF_8);
            Files.write(gl.resolve("files/game.zip"), new byte[]{1, 2, 3});
            java.util.Properties settings = Main.appSettings(gl.toString());
            check(Main.appOverlay(gl.toString(), settings).equals(gl.resolve("files/game.zip")), "wrong installed overlay");
            Files.createDirectories(gl.resolve("profiles/native-nvidia/play"));
            Files.write(gl.resolve("profiles/native-nvidia/play/script.txt"), Arrays.asList("DONE"), StandardCharsets.UTF_8);
            check(Main.recordingDirectory(gl.toString(), "play", settings).equals("profiles/native-nvidia/play"), "wrong GL recording");
            try {
                Main.recordingDirectory(gl.toString(), "install", settings);
                throw new AssertionError("missing graphics profile silently fell back");
            } catch (IOException expected) { }
            Main.graphicsProfile = "native-metal,native-nvidia";
            check(Main.recordingDirectory(gl.toString(), "play", settings).equals("profiles/native-nvidia/play"), "explicit fallback not selected");
            Files.createDirectories(gl.resolve("profiles/native-metal/play"));
            Files.write(gl.resolve("profiles/native-metal/play/script.txt"), Arrays.asList("DONE"), StandardCharsets.UTF_8);
            check(Main.recordingDirectory(gl.toString(), "play", settings).equals("profiles/native-metal/play"), "preferred profile not selected");
            Files.createDirectories(gl.resolve("profiles/native-nvidia/install"));
            Files.write(gl.resolve("profiles/native-nvidia/install/script.txt"), Arrays.asList("DONE"), StandardCharsets.UTF_8);
            try {
                Main.recordingDirectory(gl.toString(), "install", settings);
                throw new AssertionError("incomplete preferred profile used another profile's phase");
            } catch (IOException expected) { }
            Main.graphicsProfile = "native-missing,native-absent";
            try {
                Main.recordingDirectory(gl.toString(), "play", settings);
                throw new AssertionError("unlisted profile selected");
            } catch (IOException expected) { }
            check(Main.recordingDirectory(gl.toString(), "play", new java.util.Properties()).equals("play"), "GDI recording changed");
            Main.graphicsProfile = "native-nvidia";
            settings.setProperty("overlay", "../outside.zip");
            try {
                Main.appOverlay(gl.toString(), settings);
                throw new AssertionError("invalid overlay path accepted");
            } catch (IOException expected) { }
            checkRetryReports(root, Paths.get(args[0]).toAbsolutePath());
            FilesystemTests.run(Files.createDirectory(root.resolve("filesystem")));
            checkUnsupportedProfiles(root, Paths.get(args[0]).toAbsolutePath());
            checkProcesses(root, Paths.get(args[0]).toAbsolutePath());
            checkQueuedTestsAfterFailure(root, Paths.get(args[0]).toAbsolutePath());
            checkExclusiveTests(root, Paths.get(args[0]).toAbsolutePath());
        } finally {
            try (Stream<Path> paths = Files.walk(root)) {
                List<Path> files = paths.sorted(Comparator.reverseOrder()).collect(Collectors.toList());
                for (Path file : files) Files.delete(file);
            }
        }
        System.out.println("Runner regression tests passed (32 MiB heap)");
    }
}

/*
 *  Copyright (C) 2012-2025  The BoxedWine Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA 02111-1307, USA.
 */
package boxedwine.org;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.file.StandardOpenOption;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.HashSet;
import java.util.Set;
import java.util.Properties;
import java.util.Vector;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.Future;
import java.util.concurrent.Semaphore;
import java.util.concurrent.TimeUnit;
import java.util.stream.Stream;

import static java.nio.file.StandardCopyOption.REPLACE_EXISTING;

public class Main {
    static String wineZip;
    static Path userRegistry;
    static String scriptDir;
    static String boxedWineExe = "boxedwine";
    static Vector<String> extraCommands = new Vector<>();
    static boolean verbose = false;
    static String perfName = "Performance";
    static String graphicsProfile = "native-nvidia";
    static int maxAttempts = 3;
    static Set<String> exclusiveTests = new HashSet<>();
    static volatile boolean atleastOneFailed = false;
    static Path resultsDirectory;
    static final long DEFAULT_BOXEDWINE_TIMEOUT_SECONDS = TimeUnit.MINUTES.toSeconds(30);
    static final long boxedWineTimeoutSeconds = Math.max(1, Long.getLong("boxedwine.runner.timeout.seconds", DEFAULT_BOXEDWINE_TIMEOUT_SECONDS));
    static final long PROCESS_FORCED_SHUTDOWN_SECONDS = 30;

    static class Results {
        int exitCode;
        boolean scriptFinished;
        String commandLine;
        int timeToComplete;
        Vector<String> output = new Vector<>();
        Path diagnosticsDirectory;
        String skippedProfile;
        String skipReason;
    }

    static Properties appSettings(String directory) throws IOException {
        Properties settings = new Properties();
        Path path = Paths.get(directory, "automation.properties");
        if (Files.isRegularFile(path)) {
            try (java.io.Reader reader = Files.newBufferedReader(path, StandardCharsets.UTF_8)) {
                settings.load(reader);
            }
        }
        String graphics = settings.getProperty("graphics", "gdi");
        if (!graphics.equals("gdi") && !graphics.equals("opengl") && !graphics.equals("vulkan")) {
            throw new IOException("Unknown automation graphics mode: " + graphics);
        }
        for (String key : settings.stringPropertyNames()) {
            if (!key.startsWith("unsupported.")) continue;
            String profile = key.substring("unsupported.".length());
            String reason = settings.getProperty(key).trim();
            if (graphics.equals("gdi") || !profile.matches("[a-z0-9-]+") || reason.isEmpty()
                    || reason.contains("\n") || reason.contains("\r")) {
                throw new IOException("Invalid unsupported graphics profile: " + key);
            }
            if (Files.exists(Paths.get(directory, "profiles", profile))) {
                throw new IOException("Graphics profile has both recordings and an unsupported reason: " + profile);
            }
        }
        return settings;
    }

    static Path appOverlay(String directory, Properties settings) throws IOException {
        String overlay = settings.getProperty("overlay");
        if (overlay == null) return null;
        Path base = Paths.get(directory).toAbsolutePath().normalize();
        Path path = base.resolve(overlay).normalize();
        if (!path.startsWith(base) || !Files.isRegularFile(path)) {
            throw new IOException("Invalid installed overlay: " + overlay);
        }
        return path;
    }

    static String recordingProfile(String directory, Properties settings) throws IOException {
        if (settings.getProperty("graphics", "gdi").equals("gdi")) return null;
        for (String profile : graphicsProfile.split(",")) {
            // An explicit platform limitation must not fall through to a
            // shared recording intended for a different renderer.
            if (settings.containsKey("unsupported." + profile)
                    || Files.exists(Paths.get(directory, "profiles", profile))) return profile;
        }
        throw new IOException("No qualified " + graphicsProfile + " recording for " + directory);
    }

    static String recordingDirectory(String directory, String phase, Properties settings) throws IOException {
        String profile = recordingProfile(directory, settings);
        if (profile == null) return phase;
        if (settings.containsKey("unsupported." + profile)) {
            throw new IOException("Unsupported " + profile + ": " + settings.getProperty("unsupported." + profile));
        }
        String recording = "profiles/" + profile + "/" + phase;
        if (!Files.isRegularFile(Paths.get(directory, recording, "script.txt"))) {
            // Once selected, every phase must come from this profile.
            throw new IOException("No qualified " + profile + " recording for " + directory + "/" + phase);
        }
        return recording;
    }
    static public void copyFolder(Path src, Path dest) throws IOException {
        try (Stream<Path> files = Files.walk(src)) {
            files.forEach(source -> copy(source, dest.resolve(src.relativize(source))));
        }
    }

    static private void copy(Path source, Path dest) {
        try {
            Files.copy(source, dest, REPLACE_EXISTING);
        } catch (Exception e) {
            throw new RuntimeException(e.getMessage(), e);
        }
    }

    private static boolean terminateProcessTree(Process process) {
        try {
            Class<?> processHandleClass = Class.forName("java.lang.ProcessHandle");
            Object processHandle = Process.class.getMethod("toHandle").invoke(process);
            try (Stream<?> descendants = (Stream<?>)processHandleClass.getMethod("descendants").invoke(processHandle)) {
                Object[] childHandles = descendants.toArray();
                for (int i = childHandles.length - 1; i >= 0; i--) {
                    processHandleClass.getMethod("destroyForcibly").invoke(childHandles[i]);
                }
            }
            processHandleClass.getMethod("destroyForcibly").invoke(processHandle);
            return true;
        } catch (ReflectiveOperationException | LinkageError | ClassCastException e) {
            return false;
        }
    }

    private static void terminateProcess(Process process, String program) {
        if (!process.isAlive()) {
            return;
        }
        if (!terminateProcessTree(process)) {
            process.destroyForcibly();
        }
        try {
            if (!process.waitFor(PROCESS_FORCED_SHUTDOWN_SECONDS, TimeUnit.SECONDS)) {
                System.out.println("WARNING: " + program + " is still running after forced termination");
            }
        } catch (InterruptedException e) {
            process.destroyForcibly();
            Thread.currentThread().interrupt();
        }
    }

    private static void waitForStreamGobbler(Thread streamGobblerThread) {
        try {
            streamGobblerThread.join(TimeUnit.SECONDS.toMillis(5));
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    public static void runBoxedWine(String name, String directory, String scriptDir, String[] parts, Results results) throws IOException {
        Properties settings = appSettings(directory);
        boolean nativeGraphics = !settings.getProperty("graphics", "gdi").equals("gdi");
        results.exitCode = 1;
        results.scriptFinished = false;
        results.output.clear();
        String[] screenshots = {"failed.bmp", "failed_diff.bmp", "failed-screen.bmp"};
        for (String screenshot : screenshots) Files.deleteIfExists(Paths.get(directory, screenshot));
        ProcessBuilder builder = new ProcessBuilder();
        List<String> commands = new ArrayList<>();
        commands.add(boxedWineExe);
        commands.add("-automation");
        commands.add(directory+File.separator+recordingDirectory(directory, scriptDir, settings));
        commands.add("-root");
        commands.add(directory+File.separator+"root");
        commands.add("-zip");
        commands.add(wineZip);
        Path overlay = appOverlay(directory, settings);
        if (overlay != null) {
            commands.add("-zip");
            commands.add(overlay.toString());
        }
        commands.add("-w");
        commands.add(parts[0]);
        int lastIndex = -1;
        for (int i=2;i<parts.length;i++) {
            if (parts[i].equals("ARGS")) {
                lastIndex = i + 1;
                break;
            }
            commands.add(parts[i]);
        }
        for (int i=0;i<extraCommands.size();i++) {
            String option = extraCommands.elementAt(i);
            if (!nativeGraphics || (!option.equals("-novideo") && !option.equals("-hideWindow"))) commands.add(option);
        }
        if (nativeGraphics) commands.add("-hideWindow");
        commands.add("/bin/wine");
        commands.add(parts[1]);
        if (lastIndex > 1) {
            for (int i = lastIndex; i < parts.length; i++) {
                commands.add(parts[i]);
            }
        }
        builder.command(commands);
        results.commandLine = "boxedwine -automation "+directory+File.separator+scriptDir+" -root "+directory+File.separator+"root -zip \""+wineZip+"\" -w \""+parts[0]+"\" /bin/wine \""+parts[1]+"\"";
        if (lastIndex > 1) {
            for (int i = lastIndex; i < parts.length; i++) {
                results.commandLine += " " + parts[i];
            }
        }
        for (int i=0;i<extraCommands.size();i++) {
            results.commandLine+=" "+extraCommands.elementAt(i);
        }
        if (verbose) {
            System.out.println(results.commandLine);
        }
        builder.directory(new File(directory));
        builder.redirectErrorStream(true);
        Path diagnostics = results.diagnosticsDirectory == null ? null :
                Files.createDirectories(results.diagnosticsDirectory.resolve(scriptDir));
        if (diagnostics != null) Files.write(diagnostics.resolve("command.txt"), commands, StandardCharsets.UTF_8);
        Process process = null;
        StreamGobbler streamGobbler = null;
        Thread streamGobblerThread = null;
        long start = System.nanoTime();
        boolean timedOut = false;
        try {
            process = builder.start();
            streamGobbler = new StreamGobbler(process.getInputStream(), name);
            streamGobblerThread = new Thread(streamGobbler, "BoxedWineRunner output " + name);
            streamGobblerThread.setDaemon(true);
            streamGobblerThread.start();
            while (!process.waitFor(250, TimeUnit.MILLISECONDS)) {
                if (streamGobbler.failure != null) {
                    throw new IOException("Output reader failed for " + name, streamGobbler.failure);
                }
                if (System.nanoTime() - start >= TimeUnit.SECONDS.toNanos(boxedWineTimeoutSeconds)) {
                    timedOut = true;
                    terminateProcess(process, parts[1]);
                    System.out.println("Killing "+parts[1]+" after "+boxedWineTimeoutSeconds+" seconds");
                    break;
                }
            }
            results.exitCode = timedOut || process.isAlive() ? 1 : process.exitValue();
            waitForStreamGobbler(streamGobblerThread);
            if (streamGobbler.failure != null || streamGobblerThread.isAlive() || Thread.currentThread().isInterrupted()) {
                throw new IOException("Output reader did not finish successfully for " + name, streamGobbler.failure);
            }
            results.scriptFinished = streamGobbler.scriptFinished;
            results.output = streamGobbler.getLines();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            throw new IOException("Failed to run "+parts[1], e);
        } finally {
            // Worker exceptions must not leave a child running into the next attempt.
            if (process != null) {
                terminateProcess(process, parts[1]);
                try { process.getOutputStream().close(); } catch (IOException ignored) {}
                try { process.getInputStream().close(); } catch (IOException ignored) {}
            }
            if (streamGobblerThread != null) waitForStreamGobbler(streamGobblerThread);
            if (streamGobbler != null) {
                results.output = streamGobbler.getLines();
                results.scriptFinished = streamGobbler.scriptFinished;
            }
            if (diagnostics != null) {
                Files.write(diagnostics.resolve("console.log"), results.output, StandardCharsets.UTF_8);
                Files.write(diagnostics.resolve("result.properties"), Arrays.asList(
                        "exitCode=" + results.exitCode, "scriptFinished=" + results.scriptFinished,
                        "timedOut=" + timedOut, "seconds=" + (System.nanoTime() - start) / 1_000_000_000.0),
                        StandardCharsets.UTF_8);
                for (String screenshot : screenshots) {
                    Path source = Paths.get(directory, screenshot);
                    if (Files.isRegularFile(source)) Files.move(source, diagnostics.resolve(screenshot), REPLACE_EXISTING);
                }
            }
        }
    }

    public static void deleteDir(File file) throws IOException {
        if (file.isDirectory()) {
            File[] entries = file.listFiles();
            if (entries != null) {
                for (File entry : entries) {
                    deleteDir(entry);
                }
            }
        }
        if (!file.delete()) {
            file.deleteOnExit();
        }
    }

    public static String[] getLines(String path) {
        try {
            List lines = Files.readAllLines(Paths.get(path));
            String[] result = new String[lines.size()];
            for (int i=0;i<lines.size();i++) {
                result[i] = (String)lines.get(i);
            }
            return result;
        } catch (IOException e) {

        }
        return new String[0];
    }

    public static void runTest(String name, String filesPath, String path, Results results) throws IOException {
        Properties settings = appSettings(path);
        String profile = recordingProfile(path, settings);
        String reason = profile == null ? null : settings.getProperty("unsupported." + profile);
        if (reason != null) {
            reason = reason.trim();
            if (results.diagnosticsDirectory != null) {
                Properties diagnostic = new Properties();
                diagnostic.setProperty("status", "skipped");
                diagnostic.setProperty("executable", boxedWineExe);
                diagnostic.setProperty("graphicsProfile", profile);
                diagnostic.setProperty("reason", reason);
                try (java.io.Writer writer = Files.newBufferedWriter(
                        results.diagnosticsDirectory.resolve("result.properties"), StandardCharsets.UTF_8)) {
                    diagnostic.store(writer, "Explicit native platform limitation; no process launched");
                }
            }
            results.skippedProfile = profile;
            results.skipReason = reason;
            return;
        }
        Files.deleteIfExists(Paths.get(path, "perf-" + perfName + ".csv"));
        Files.deleteIfExists(Paths.get(path, "perf-" + perfName + ".json"));
        File rootPath = new File(path+File.separator+"root");
        if (rootPath.exists()) {
            deleteDir(rootPath);
        }
        rootPath.mkdir();
        if (userRegistry != null && settings.getProperty("graphics", "gdi").equals("gdi")) {
            Path registry = rootPath.toPath().resolve(PrepareFilesystem.USER_REG);
            Files.createDirectories(registry.getParent());
            Files.copy(userRegistry, registry, REPLACE_EXISTING);
        }
        File copiedFilesPath = new File(path+File.separator+"root"+File.separator+"files");
        if (appOverlay(path, settings) == null) {
            copyFolder(new File(filesPath).toPath(), copiedFilesPath.toPath());
        }

        String[] installLines = getLines(path + File.separator+"Install.txt");
        String[] installLines2 = getLines(path + File.separator+"Install2.txt");
        String[] playLines = getLines(path + File.separator+"Play.txt");

        long startTime = System.currentTimeMillis();
        if (installLines.length>0) {
            if (installLines.length<2) {
                throw new IOException(path+File.separator+"Install.txt needs to have 2 lines");
            }
            runBoxedWine(name, path, "install", installLines, results);
            if (results.exitCode!=111) {
                return;
            }
        }
        if (installLines2.length>0) {
            if (installLines2.length<2) {
                throw new IOException(path+File.separator+"Install2.txt needs to have 2 lines");
            }
            runBoxedWine(name, path, "install2", installLines2, results);
            if (results.exitCode!=111) {
                return;
            }
        }
        String parseFile = null;
        String parseKey = null;

        if (playLines.length>0) {
            if (playLines.length<2) {
                throw new IOException(path+File.separator+"Play.txt needs to have 2 lines");
            }
            if (playLines[0].startsWith("PARSE_FILE=")) {
                parseFile = playLines[0].substring(11);
                String[] tmp = new String[playLines.length - 1];
                for (int i=0;i<playLines.length - 1;i++) {
                    tmp[i] = playLines[1+i];
                }
                playLines = tmp;
            }
            if (playLines[0].startsWith("PARSE_KEY=")) {
                parseKey = playLines[0].substring(10);
                String[] tmp = new String[playLines.length - 1];
                for (int i=0;i<playLines.length - 1;i++) {
                    tmp[i] = playLines[1+i];
                }
                playLines = tmp;
            }
            runBoxedWine(name, path, "play", playLines, results);
        }
        results.timeToComplete = (int)((System.currentTimeMillis()-startTime)/1000);
        if (results.exitCode==111) {
            if (parseFile != null && parseKey != null) {
                try {
                    File file = new File(path+File.separator+"root"+parseFile);
                    System.out.println("Looking in " + file.getPath());

                    String[] parseLines = null;

                    if (file.isFile() && file.exists()) {
                        System.out.println("Using " + file.getPath());
                        parseLines = getLines(file.getAbsolutePath());
                    }
                    if (file.isDirectory() && file.exists()) {
                        System.out.println("Searching directory");
                        for (File sub : file.listFiles()) {
                            if (sub.isFile()) {
                                System.out.println("Using " + sub.getPath());
                                parseLines = getLines(sub.getAbsolutePath());
                                break;
                            }
                        }
                    }

                    if (parseLines == null) {
                        System.out.println("Did not find any lines");
                        results.exitCode = 1;
                    } else {
                        boolean foundKey = false;
                        for (String line : parseLines) {
                            if (line.startsWith(parseKey)) {
                                System.out.println("Found key: "+line);
                                foundKey = true;
                                String value = line.substring(parseKey.length());
                                String originalValue = value;
                                if (value.contains(".")) {
                                     double d = Double.parseDouble(value) * 10000;
                                     int i=(int)d;
                                     value = String.valueOf(i);
                                }
                                String header = "platform,value";
                                String platform = "Platform";
                                String testName = perfName;

                                if (testName.contains("-")) {
                                    platform = testName.substring(testName.indexOf('-')+1);
                                    testName = testName.substring(0, testName.indexOf('-'));
                                }
                                String json = "{\n" +
                                        "    \"name\": \""+perfName+"\",\n" +
                                        "    \"value\": "+originalValue+"\n}";
                                Files.write(Paths.get(path + File.separator + "perf-" + perfName + ".json"), json.getBytes());
                                String csv = perfName + "\n" + originalValue;
                                Path csvPath = Paths.get(path + File.separator + "perf-" + perfName + ".csv");
                                Files.write(csvPath, csv.getBytes());
                                System.out.println("Wrote " + csvPath.toString());
                            }
                        }
                        if (!foundKey) {
                            System.out.println("Did not find key");
                            results.exitCode = 1;
                        }
                    }
                } catch (Exception e) {
                    results.exitCode = 1;
                    System.out.println(e.getMessage());
                }
            }
            deleteDir(rootPath);
        }
    }

    public static void runTest(String name) {
        Results results = null;
        for (int i=0;i<maxAttempts;i++) {
            results = new Results();
            try {
                results.diagnosticsDirectory = Files.createDirectories(resultsDirectory.resolve(name).resolve("attempt-" + (i + 1)));
                RetryReport.progress(results.diagnosticsDirectory.getParent(), i + 1, "incomplete");
                runTest(name, scriptDir + File.separator + name + File.separator + "files", scriptDir + name, results);
            } catch (IOException e) {
                results.exitCode = 1;
                e.printStackTrace();
                if (results.diagnosticsDirectory != null) {
                    try {
                        Files.write(results.diagnosticsDirectory.resolve("error.txt"),
                                Arrays.asList(e.toString()), StandardCharsets.UTF_8);
                    } catch (IOException diagnosticError) { diagnosticError.printStackTrace(); }
                }
                if (Thread.currentThread().isInterrupted()) {
                    atleastOneFailed = true;
                    return;
                }
            }
            if (results.skipReason != null) {
                RetryReport.progress(results.diagnosticsDirectory.getParent(), i + 1, "skipped");
                System.out.println("SKIP   " + name + " (" + results.skippedProfile + "): " + results.skipReason);
                return;
            }
            if (results.exitCode == 111) {
                RetryReport.progress(results.diagnosticsDirectory.getParent(), i + 1, "passed");
                System.out.println("OK     " + name + " completed in " + results.timeToComplete + " seconds");
                return;
            }
            if (i + 1 == maxAttempts && results.diagnosticsDirectory != null) {
                RetryReport.progress(results.diagnosticsDirectory.getParent(), i + 1, "failed");
            }
            if (i + 1 < maxAttempts) System.out.println("RETRY  " + name);
        }
        System.out.println("FAILED " + name + ".  Error Code " + results.exitCode);
        atleastOneFailed = true;
        if (results.scriptFinished) {
            System.out.println("    Script succeeded but Boxedwine did not exit cleanly");
        }
        System.out.println(results.commandLine);
        for (String line : results.output) {
            System.out.println("    " + line);
        }
    }

    public static void main(String[] args) {
        for (int i=0;i<args.length;i++) {
            System.out.println(args[i]);
        }
        if (args.length<2) {
            System.out.print("You must pass in <zip dir> and <script dir>");
            System.exit(3);
            return;
        }
        int index=0;
        for (;index<args.length;index++) {
            if (args[index].equals("-v")) {
                verbose = true;
            } else if (args[index].equals("-attempts")) {
                if (++index == args.length) throw new IllegalArgumentException("Missing attempt count");
                try {
                    maxAttempts = Integer.parseInt(args[index]);
                } catch (NumberFormatException e) {
                    throw new IllegalArgumentException("Invalid attempt count: " + args[index], e);
                }
                if (maxAttempts < 1) throw new IllegalArgumentException("Invalid attempt count: " + args[index]);
                continue;
            } else if (args[index].equals("-name")) {
                perfName = args[index + 1];
                index++;
                continue;
            } else if (args[index].equals("-user-reg")) {
                userRegistry = Paths.get(args[++index]).toAbsolutePath();
                if (!Files.isRegularFile(userRegistry)) {
                    throw new IllegalArgumentException("Missing automation registry: " + userRegistry);
                }
                continue;
            } else if (args[index].equals("-graphics-profile")) {
                graphicsProfile = args[++index];
                if (!graphicsProfile.matches("[a-z0-9-]+(,[a-z0-9-]+)*")) throw new IllegalArgumentException("Invalid graphics profile");
                continue;
            } else if (args[index].equals("-exclusive-tests")) {
                if (++index == args.length) throw new IllegalArgumentException("Missing exclusive test names");
                for (String name : args[index].split(",", -1)) {
                    if (!name.matches("[a-z0-9][a-z0-9_-]*") || !exclusiveTests.add(name)) {
                        throw new IllegalArgumentException("Invalid exclusive test list: " + args[index]);
                    }
                }
                continue;
            } else {
                break;
            }
        }
        wineZip = args[index++];
        scriptDir = args[index++];
        if (!scriptDir.endsWith("\\") && !scriptDir.endsWith("/")) {
            scriptDir+=File.separator;
        }
        if (args.length>1) {
            boxedWineExe = args[index++];
        }
        if (verbose) {
            System.out.println("zipDir = "+wineZip);
            System.out.println("scriptDir = "+scriptDir);
            System.out.println("boxedWineExe = "+boxedWineExe);
        }
        if (args.length>2) {
            for (;index<args.length;) {
                extraCommands.addElement(args[index++]);
            }
        }
        File dir = new File(scriptDir);
        File[] scripts = dir.listFiles();
        if (scripts==null) {
            System.out.println("Did not find any script folder in "+scriptDir);
            System.exit(2);
            return;
        }
        Arrays.sort(scripts);
        for (String name : exclusiveTests) {
            if (!Files.isDirectory(Paths.get(scriptDir, name))) {
                throw new IllegalArgumentException("Unknown exclusive test: " + name);
            }
        }
        try {
            Path parent = Paths.get("automation-results").toAbsolutePath();
            Files.createDirectories(parent);
            // Separate runner invocations, including Win32/Win64 runs that
            // reuse the same scripts directory.
            resultsDirectory = Files.createTempDirectory(parent, "run-");
            RetryReport.start(resultsDirectory, scripts, boxedWineExe, graphicsProfile, perfName);
            System.out.println("Automation diagnostics: " + resultsDirectory);
        } catch (IOException e) {
            throw new IllegalStateException("Cannot create automation diagnostics directory", e);
        }
        long startTime = System.currentTimeMillis();
        int cores = Runtime.getRuntime().availableProcessors();
        if (cores > 4) {
            cores = cores / 2 + 1;
        } else if (cores == 4) {
            cores = 2;
        }
        System.out.println("Starting automation: using " + cores + " cores.");
        ExecutorService exec = Executors.newFixedThreadPool(cores);
        // Taking every permit keeps a memory-heavy app, including its retries,
        // alone. Fairness stops later ordinary tests from delaying it forever.
        final int allSlots = cores;
        Semaphore slots = new Semaphore(allSlots, true);
        List<Future<?>> tests = new ArrayList<>();
        for (File f : scripts) {
            if (f.isDirectory()) {
                tests.add(exec.submit(() -> {
                    int permits = exclusiveTests.contains(f.getName()) ? allSlots : 1;
                    try {
                        slots.acquire(permits);
                    } catch (InterruptedException e) {
                        atleastOneFailed = true;
                        Thread.currentThread().interrupt();
                        return;
                    }
                    try {
                        if (exclusiveTests.contains(f.getName())) {
                            System.out.println("Running exclusively: " + f.getName());
                        }
                        runTest(f.getName());
                    } finally {
                        slots.release(permits);
                    }
                }));
            }
        }

        exec.shutdown();
        try {
            // Each child process already has a timeout and each app has a
            // bounded number of attempts. Let queued apps finish regardless
            // of the total suite duration or another app's failure.
            for (Future<?> test : tests) {
                try {
                    test.get();
                } catch (ExecutionException e) {
                    atleastOneFailed = true;
                    System.err.println("Automation worker failed:");
                    e.getCause().printStackTrace();
                }
            }
        } catch (InterruptedException ex) {
            atleastOneFailed = true;
            exec.shutdownNow();
            Thread.currentThread().interrupt();
        }

        int elapsedTime = (int)((System.currentTimeMillis()-startTime)/1000);
        int minutes = elapsedTime / 60;
        int seconds = elapsedTime - minutes*60;
        System.out.println("Total Time: "+minutes+"m "+seconds+"s");
        if (atleastOneFailed) {
            System.out.println("1 or more scripts failed:  Exiting with code 1");
            System.exit(1);
        }
    }
}

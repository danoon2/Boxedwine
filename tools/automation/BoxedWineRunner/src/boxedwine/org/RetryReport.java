package boxedwine.org;

import java.io.File;
import java.io.IOException;
import java.io.Writer;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.Properties;

// Small, atomic progress records survive a killed runner. Jenkins only reads
// records bearing its current BUILD_TAG, never stale workspace diagnostics.
final class RetryReport {
    static void write(Path path, Properties values) throws IOException {
        Path temporary = path.resolveSibling(path.getFileName() + ".tmp");
        try (Writer writer = Files.newBufferedWriter(temporary, StandardCharsets.UTF_8)) {
            values.store(writer, "Boxedwine automation retry report v1");
        }
        Files.move(temporary, path, StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
    }

    static void start(Path directory, File[] scripts, String executable, String profile, String name) throws IOException {
        Properties values = new Properties();
        values.setProperty("schema", "1");
        values.setProperty("buildTag", System.getenv("BUILD_TAG") == null ? "" : System.getenv("BUILD_TAG"));
        values.setProperty("executable", executable);
        values.setProperty("profile", profile);
        values.setProperty("name", name);
        int count = 0;
        for (File script : scripts) {
            if (script.isDirectory()) values.setProperty("case." + count++, script.getName());
        }
        values.setProperty("cases", Integer.toString(count));
        write(directory.resolve("run.properties"), values);
    }

    static void progress(Path directory, int attempts, String status) {
        Properties values = new Properties();
        values.setProperty("attempts", Integer.toString(attempts));
        values.setProperty("status", status);
        try {
            write(directory.resolve("case.properties"), values);
        } catch (IOException failure) {
            throw new IllegalStateException("Cannot record automation retry progress", failure);
        }
    }
}

package com.comunita;

import org.yaml.snakeyaml.Yaml;

import java.io.IOException;
import java.io.InputStream;
import java.io.UncheckedIOException;
import java.util.Map;

public final class Config {

    private final Map<String, Object> root;

    private Config(Map<String, Object> root) {
        this.root = root;
    }

    public static Config load() {
        try (InputStream in = Config.class.getResourceAsStream("/config.yaml")) {
            if (in == null) {
                throw new IllegalStateException("config.yaml non trovato nel classpath");
            }
            return new Config(new Yaml().load(in));
        } catch (IOException e) {
            throw new UncheckedIOException(e);
        }
    }

    @SuppressWarnings("unchecked")
    private Object get(String... path) {

        Object node = root;

        for (String key : path) {

            node = ((Map<String, Object>) node).get(key);

            if (node == null) {
                throw new IllegalStateException("config: chiave assente: " + String.join(".", path));
            }
        }

        return node;
    }

    public String str(String... path) {
        return String.valueOf(get(path));
    }

    public String strEnv(String envVar, String... path) {
        String env = System.getenv(envVar);
        if (env != null && !env.isBlank()) {
            return env;
        }
        return str(path);
    }

    public int integer(String... path) {
        return ((Number) get(path)).intValue();
    }

    public double dbl(String... path) {
        return ((Number) get(path)).doubleValue();
    }
}

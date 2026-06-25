package com.comunita;

import org.yaml.snakeyaml.Yaml;

import java.io.IOException;
import java.io.InputStream;
import java.io.UncheckedIOException;
import java.util.Map;

/**
 * Configurazione runtime caricata da resources/config.yaml (§2 del piano).
 *
 * Wrapper minimale sulla mappa annidata di SnakeYAML: navigazione per path
 * (es. str("mqtt", "broker")), così non serve un POJO per ogni sezione.
 */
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
        // Inizia la ricerca partendo dal nodo radice dello YAML (l'intero file)
        Object node = root;
        
        // Attraversa la struttura annidata dello YAML chiave per chiave (es. "coap", poi "port")
        for (String key : path) {
            // Converte il nodo corrente in mappa ed estrae il valore associato alla chiave corrente
            node = ((Map<String, Object>) node).get(key);
            
            // Se la chiave non esiste, interrompe con un errore chiaro specificando il percorso
            if (node == null) {
                throw new IllegalStateException("config: chiave assente: " + String.join(".", path));
            }
        }
        
        // Restituisce l'oggetto finale trovato (stringa, numero, sotto-mappa, ecc.)
        return node;
    }

    public String str(String... path) {
        return String.valueOf(get(path));
    }

    /**
     * Come {@link #str}, ma una variabile d'ambiente, se valorizzata, ha la
     * precedenza sul valore in config.yaml. Serve a derivare il bind CoAP dal
     * prefisso del tunnel senza editare il file committato (es. demo_services.sh
     * esporta COAP_BIND_ADDRESS=fd11::1 quando gira con PREFIX=fd11::1/64).
     */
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

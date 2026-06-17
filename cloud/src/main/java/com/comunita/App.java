package com.comunita;

/**
 * Entry point della Cloud App (§2, §1.2 del piano).
 *
 * Scheletro di Fase 0 (task 0.3b): garantisce che il progetto Maven compili e
 * produca un jar eseguibile con tutte le dipendenze (Paho, Californium, Jackson,
 * Connector/J, HikariCP, picocli). I componenti reali — MqttIngest, RegistryResource,
 * CommandClient, ControlLogic, Cli — verranno aggiunti nelle Fasi 1–3.
 */
public final class App {

    private App() {
    }

    public static void main(String[] args) {
        System.out.println("Comunita P2P - Cloud App :: scheletro Fase 0. "
                + "Componenti MQTT/CoAP/control/CLI in arrivo (Fasi 1-3).");
    }
}

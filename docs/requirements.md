# Functional & Non-Functional Requirements

| ID | Requirement | Implementation Module |
|---|---|---|
| FR-01 | Start and stop receiver reliably | `ReceiverController`, `StateMachine`, `IpcServer` |
| FR-02 | Configurable device name | `ConfigManager`, `DiscoveryService` |
| FR-03 | Discoverable on local network | `DiscoveryService` (`_googlecast._tcp`) |
| FR-04 | Compatible Android phones can connect | `CastServer`, `CertManager`, `DeviceAuthHandler` |
| FR-05 | Establish Cast session | `SessionManager`, `ApplicationRegistry` |
| FR-06 | Accept screen-mirroring stream | `MirroringApplication`, `StreamingSession` |
| FR-07 | Decode and display video | `VideoDecoder`, `VideoRenderer`, `DisplayManager` |
| FR-08 | Decode and play audio | `AudioDecoder`, `AudioOutput` |
| FR-09 | Handle disconnects gracefully | `CastServer`, `ReceiverController` |
| FR-10 | Recover from failed sessions | `StateMachine` (`RECOVERING`), `MediaPipeline` |
| FR-11 | Controlled by Titans Launcher | `IpcServer`, `titans_cast_client.py` |
| FR-12 | Run independently of Titans | `main.cpp`, `titans-cast-receiver.service` |

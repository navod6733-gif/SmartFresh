# ESP32 integration contract (future hardware phase)

This project includes the backend endpoints, not finished firmware. First verify the REST API with simulation enabled. Use a separate test account for simulation and a fresh account/batches for actual hardware. Before attaching hardware, stop simulated operation, reconcile physical net weights with app quantities, cancel queued commands, and set SIMULATION_ENABLED=false, DEVICE_USER to the registered account email and DEVICE_KEY to a long random secret. Restart backend. The Docker default port binding is localhost only; if needed for ESP32 on a trusted LAN, change backend port binding to `8080:8080` and limit Windows firewall access to the trusted private network. For real deployment use TLS and per-device credentials. Do not expose the demo stack to the public internet.

All requests below are POST with `X-Device-Key` and `Content-Type: application/json`. Device timestamps are currently server receipt timestamps. Three slots belong to one account; slot 1 has the dispenser.

| Path | JSON body | Result |
|---|---|---|
| /api/device/weight | {"slot":1,"grams":750,"stable":true} | Net weight in grams (tare removed). Unexpected increases are ignored; updates require >=5 g decrease. |
| /api/device/environment | {"temperature":29.5,"humidity":68} | Ambient DHT22 reading |
| /api/device/claim | {} | `command` object or null; contains `id`, `device_slot`, `requested_g` |
| /api/device/complete/{id} | {"actual_g":48.5,"success":true} | Records actual dispensed amount; failure may still record partial dispensing |

Firmware design requirements (not implemented/tested in this app release):
- Calibrate and tare each HX711/load cell with the empty hopper installed. The 5 kg limit includes the container and mounting load. Use a stable platform and a way to distinguish lifting the container from genuine removal (fixed hopper preferred). Do not send unstable readings; median/averaging and stable settling checks are required. Zero readings caused by lifting must not be treated as food removal.
- Servo gate must default closed on boot, be physically guarded and run from an adequately rated external supply (common ground with ESP32). Do not dispense unattended. Fit food-safe contact surfaces, separate electronics from food, test flow and jams using dry grains only.
- Claim one command, check availability and physical safety locally, measure a stable pre-weight, pulse the gate and close it, wait for settling and compare weight. Stop on target, timeout, excessive loss, sensor failure or jam; report actual loss even if partial. Never replay a command after uncertain completion. Persist command ID and measured outcome locally until successfully acknowledged. The server deliberately does not automatically requeue a running command.
- Queued commands expire after two minutes when the device polls. A running command with lost acknowledgment requires manual reconciliation before further dispensing; the current app has no recovery UI for that state. This is a hardware-phase blocker, not a production-ready controller.
- Separate servo motion and weighing. No servo operation on power/sensor fault; use a physical cutoff and emergency close design. Use local safety limits independent of server commands. The app blocks past recorded expiry dates, but that is not food-safety validation.
- DHT22 samples ambient air; do not use it to infer spoilage. Set threshold alerts based on the intended storage use. Read at suitable intervals (e.g., 10 seconds), check errors, and send stable readings.

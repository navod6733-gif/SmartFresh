# SmartFresh — backend-first development package

This package reuses the previous SmartFresh prototype, removes the React frontend, and adds REST endpoints for server-side nutrition summaries and a starter food catalog. It is intended for the **backend, AI and ML phase** before ESP32 hardware and the eventual React Native/Expo app. No chatbot or recipe generator.

## 1. Start on Windows

1. Install and launch Docker Desktop (https://www.docker.com/products/docker-desktop/). Install Postman (https://www.postman.com/downloads/) for API testing. Extract the archive and open the `SmartFresh_Backend` folder in VS Code or IntelliJ.
2. In PowerShell, in the project folder:
   ```powershell
   Copy-Item .env.example .env
   docker compose up --build -d
   docker compose ps
   ```
   Do not overwrite an existing `.env` containing credentials. The first build needs internet. Check `docker compose logs -f backend` if startup fails. Ctrl+C exits log following, not the services.
3. Check http://localhost:8080/api/health (expect `status: ok`) and http://localhost:8000/docs (FastAPI interactive documentation). There is deliberately no frontend on port 5173.
4. Stop with `docker compose down`. MySQL data persists. `docker compose down -v` deletes it; only use for intentional reset.

This package has a separate Compose project name and a new database volume. Stop the old full application stack first to avoid port conflicts. Do not attach the old database volume directly: this release adds a `movement.source` column and is intended to start with a fresh database. No migration/import from the old database is supplied. Never delete the previous volume to resolve a port conflict.

## 2. Verify using Postman

Import `docs/SmartFresh.postman_collection.json`. Run the folder **01 Simulation workflow – run in order** using Collection Runner or send requests in numerical order. The collection stores token, container, food, movement and command IDs automatically. It registers a new test account on each run. Expected: 500 g oats -> simulate DHT22 and 50 g dispense -> 450 g remaining -> classify 50 g as eaten -> 194.5 kcal, 8.45 g protein -> cold-start response for new batch -> synthetic sample forecast. The numbered flow assumes simulation and the demo model are enabled (default). Optional folder includes login, barcode, image upload and direct ML calls. Alternatively, run `python docs/smoke_test.py` (Python 3) against the started stack.

## 3. Main REST API (port 8080)

All endpoints except health, register/login and device endpoints require `Authorization: Bearer <token>`.

| Method | Path under /api | Purpose |
|---|---|---|
| GET | /health | Service health |
| POST | /auth/register, /auth/login | Account/session |
| POST | /auth/logout | Revoke session |
| GET | /state | Inventory, containers, movements, recent weights and environment, commands, alerts |
| GET | /catalog?q=oats | Illustrative local food reference (12 foods) |
| POST | /food | Register a batch with reviewed nutrition and expiry data |
| PATCH | /food/{id} | Update metadata |
| DELETE | /food/{id} | Archive empty, reconciled batch |
| POST | /food/{id}/weight | Record manually measured remaining quantity |
| GET | /lookup/barcode/{code} | Open Food Facts lookup |
| POST | /lookup/image | Gemini multipart photo recognition (field `image`) |
| POST | /simulate/environment | Simulate DHT22 readings |
| POST | /simulate/weight | Simulate net food weight |
| POST | /dispense | Queue portion request |
| POST | /dispense/{id}/simulate | Simulate completed dispense |
| POST | /dispense/{id}/cancel | Cancel queued command |
| POST | /movement/{id}/classify | consumed / discarded / cooking / transferred |
| GET | /nutrition?days=7 | Daily, period and today's estimated nutrients (1–90 days) |
| GET | /prediction/{food_id} | Batch prediction or explicit cold-start/horizon status |
| GET | /prediction/demo | Fictional prediction scenario |
| PUT | /settings | Set thresholds and calorie goal |

Actual ESP32 endpoints and safety requirements: `docs/IOT_API.md`. The backend uses a 2-day expiry alert, configurable stock and ambient thresholds, and one batch per container. Alerts are returned with `/state`; there is no background notification delivery yet. `/nutrition` calculates from confirmed eaten movements, uses per-100-g snapshots, counts missing nutrient fields, and returns totals for the full requested period rather than only the last 500 movements. Simulated data can appear in test-account summaries. Do not mix simulation accounts with real pilot data.

## 4. AI image recognition

Obtain a Gemini API key at https://aistudio.google.com/apikey. Choose an image-capable model actually available in your account (https://ai.google.dev/gemini-api/docs/models). Free quota depends on your account, model and region; no guarantee. In `.env`, set `GEMINI_API_KEY` and `GEMINI_MODEL` (exact model ID, without `models/`). Run `docker compose up -d --force-recreate backend`. In Postman choose a photo file in the multipart `image` field. Use JPEG/PNG/WebP under 5 MB. Model outputs are suggestions: review identity, printed date and nutrient basis before submitting `/food`. Avoid sensitive photos. Missing values remain unknown. API keys stay in the backend. Barcode lookup uses Open Food Facts and may fail or be incomplete. The local catalog is illustrative, not a complete validated nutrition database; verify against labels or trusted food composition records. Never use per-100-ml nutrient data as per-100-g data.

## 5. ML service

FastAPI endpoints: `GET /health`, `POST /predict`. Input example:

```json
{"current_g":650,"days_left":4,"history":[40,60,0,50,45,30,55,0,40,60,30,55,45,50]}
```

The Random Forest estimates next-day usage from 14 days of completed usage history, rolling means, variability, zero-use days, current quantity and days to expiry. It iterates predictions for a maximum 30-day horizon. Risk is a heuristic based on projected leftover fraction, not a probability of spoilage. The default model is trained on synthetic data and outputs `synthetic_demo`; do not treat demo scores as real validation. The ML model does not currently use DHT22 readings. Real forecasts need adequate history and real training data. The backend currently assumes unlogged days are zero use, which is only reasonable with complete observation. Simulated movements are tagged; when simulation is disabled, batches containing simulated movements are rejected for real forecasts. Use fresh real accounts and batches.

Collect real observations during the hardware phase. Follow `ml/training-template.csv`: batch ID, date, starting grams, confirmed usage (eaten + cooking), days until expiry, `source=real`. Exclude simulation, transfers, disposal and partial or unobserved days. CSV preparation is manual. Train after at least 40 valid rolling-window samples and adequate chronological holdout data (generally several weeks and batches). Put your file at `ml/real.csv`, then:

```powershell
docker compose run --rm ml python train.py --csv /app/real.csv
docker compose restart ml
```

Compare MAE/RMSE to historical-average baseline. Set `ALLOW_DEMO_MODEL=false` in `.env` and recreate ML to disable automatic synthetic model training. Do not load untrusted joblib files. The trainer persists to `ml/models/forest.joblib`.

## 6. Alternative local development without Docker

Install Java 17 or newer and Maven, Python 3.12, and MySQL 8.4 for real database testing. The Java service defaults to a local H2 file database for development; for MySQL create a dedicated database/user and set DB_URL, DB_USER, DB_PASSWORD. `.env` is only read by Compose; set environment variables manually for local runs. In separate PowerShell terminals:

```powershell
cd ml
python -m venv .venv
.\.venv\Scripts\python -m pip install -r requirements.txt
.\.venv\Scripts\python -m uvicorn app:app --port 8000
```

```powershell
cd backend
mvn spring-boot:run
```

Use `mvn test` in backend and `python -m pytest -q` in the ML Python environment (install pytest first). Do not use the old H2 database file with this schema.

## 7. Current test status and remaining work

- Six ML unit tests passed in the generation environment. Postman collection and archive are statically checked; end-to-end workflow and new Java tests are supplied but not executed because Maven, Docker and dependency downloads are unavailable here. Live Gemini, Open Food Facts, MySQL and ESP32 are not verified here.
- Use this as local prototype source code, not a production-ready deployment. No automatic retraining, push delivery, complete food composition database, scientific freshness detection or physical firmware. Device endpoints support the future hardware phase; the running-command lost-acknowledgement recovery workflow needs completion before physical servo testing. Do not attach hardware until the safety requirements in `docs/IOT_API.md` have been addressed.
- Local defaults and localhost port bindings are for development. Do not expose publicly. Production authentication hardening, HTTPS, per-device credentials, mobile token storage and notification integration are later tasks. One account/three container slots, one servo slot; mobile UI deliberately deferred.

Next milestone: run all numbered Postman tests, verify live AI recognition with your own key, then proceed to hardware calibration and integration. Collect real consumption history, retrain and evaluate ML, and finally build the mobile application against these same APIs.

# SmartFresh
IoT-ready smart pantry web application with Java Spring Boot REST APIs, H2/MySQL storage, React/Vite frontend, Gemini food lookup and a Python Random Forest waste prediction service.

This software-only repository excludes Arduino firmware and the Android project. The simulation workflow does not require hardware. The DHT11 dashboard and device API present in the uploaded source are retained.

## Local development (Windows)
Install Java 17 or newer, Maven, Node.js and Python (see ML requirements). Run each command group in a separate terminal from the repository root. Set actual secrets locally; never commit them. Use simulation mode for software testing.

```cmd
cd backend
set "SIMULATION_ENABLED=true"
mvn spring-boot:run
```

```cmd
cd frontend
npm ci
npm run dev
```

```cmd
cd ml
python -m venv .venv
.venv\Scripts\activate
pip install -r requirements.txt
set "ALLOW_DEMO_MODEL=true"
uvicorn app:app --host 127.0.0.1 --port 8000
```

Open http://localhost:5173. Backend health: http://localhost:8080/api/health. ML health: http://localhost:8000/health. Demo ML predictions are not validated real-world predictions.

To serve the web UI directly from Spring Boot, run `npm run build` in `frontend`, copy the contents of `frontend/dist/` into `backend/src/main/resources/static/` and restart Spring Boot. The generated bundle is excluded from version control. For Docker, set DB_PASSWORD and DB_ROOT_PASSWORD in your local `.env` before running `docker compose up --build`.

## Tests and documentation
- Backend: `cd backend` then `mvn test`.
- ML: `cd ml` then `python -m unittest discover -v` (see `test_model.py`).
- See `docs/backend-guide.md`, `docs/IOT_API.md`, Postman collection and smoke test for existing documentation. Some older instructions reference original folder names; this repository uses `backend`, `frontend`, `ml` and `docs` at the root. Hardware API documentation is retained for later integration.

## Team responsibilities
1. Backend and database
2. React frontend and UI
3. AI/ML service and integration
4. Testing, documentation and deployment

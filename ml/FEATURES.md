# Waste prediction inputs and assumptions

`POST /predict` accepts `current_g` (0–5000 g), `days_left` (0–36500) and up to 30 daily usage values in `history` (0–5000 g each). History is ordered oldest to newest and should contain confirmed usage for completed days, including zero-use days. At least 14 days are required for a forecast; horizons above 30 days are unsupported. At zero days the service uses an expiry rule, not the forest.

The forest predicts next-day usage in grams using seven features in this order:

1. Current stock (g).
2. Days until expiry, capped at 30.
3. Mean usage over the last 3 days.
4. Mean usage over the last 7 days.
5. Mean usage over the last 14 days.
6. Population standard deviation of usage over the last 14 days.
7. Fraction of the last 14 days with zero usage.

The API iteratively forecasts usage until expiry, clamping each predicted daily usage to the available stock. Predicted leftover fraction >= 50% is High, >= 20% is Medium, and below 20% is Low. These are project-defined risk bands, not measured probabilities of waste or spoilage.

Temperature and humidity are not model features. Incorrect load-cell readings can corrupt usage history. Use verified measurements. Synthetic demo predictions are not real-world validated.

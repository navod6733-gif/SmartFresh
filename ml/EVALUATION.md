# Model evaluation and limitations

## Reproduction

Use Python 3.11+ and install `requirements-dev.txt` in a virtual environment. Run these commands from `ml/`:

```sh
python -m pytest -q
python evaluate.py --demo
```

## Initial assisted verification

The code was checked in a clean environment without a saved model. All 19 tests passed, including the 13 newly added input-validation and reproducibility test cases. The synthetic holdout evaluation produced the following results (scikit-learn 1.8.0, NumPy 2.3.5):

| Metric | Result |
| --- | ---: |
| Training samples | 1200 |
| Held-out samples | 300 |
| Daily usage MAE | 41.25 g |
| Daily usage RMSE | 57.22 g |
| 7-day mean baseline MAE | 44.01 g |

The split and forest use seed 42. These metrics describe the one-day forecast on generated examples, not the accuracy of real-world waste estimates. The tests must be rerun locally, particularly if a saved model or different dependency versions are present.

## Real-data validation pending

Collect complete daily records of verified usage, with batch ID, date, starting stock, usage, days left and `source=real`. Keep 14 consecutive history days for each evaluated observation. The real-data training function requires at least 40 valid windows and a chronological holdout with at least 25 training and 8 test records. Use `python evaluate.py --csv PATH` to evaluate without saving or replacing the deployed model.

Real usage observations were not supplied with the package. The example row in the CSV template is not training data. Before claiming real-world performance, report holdout MAE and RMSE, compare against the baseline, and test predicted leftover quantities against actual expiry outcomes. Correct the mechanical load-cell issue before collecting usage data. The model does not detect spoilage, and DHT11 readings are not model inputs.

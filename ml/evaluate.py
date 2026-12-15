"""Evaluate daily usage on a holdout without saving or replacing a model."""
import argparse
import json
import numpy as np
from sklearn.ensemble import RandomForestRegressor
from sklearn.metrics import mean_absolute_error, mean_squared_error
from sklearn.model_selection import train_test_split
from model import synthetic, train_real


def evaluate_demo():
    x, y = synthetic()
    x_train, x_test, y_train, y_test = train_test_split(
        x, y, test_size=0.2, random_state=42
    )
    forest = RandomForestRegressor(
        n_estimators=100, min_samples_leaf=5, random_state=42, n_jobs=1
    ).fit(x_train, y_train)
    predictions = np.clip(forest.predict(x_test), 0, x_test[:, 0])
    baseline = np.minimum(x_test[:, 0], x_test[:, 3])
    return {
        'mode': 'synthetic_holdout', 'train_rows': len(x_train),
        'test_rows': len(x_test),
        'mae_g': float(mean_absolute_error(y_test, predictions)),
        'rmse_g': float(mean_squared_error(y_test, predictions) ** 0.5),
        'baseline_mae_g': float(mean_absolute_error(y_test, baseline)),
        'warning': 'Synthetic examples only; not real household validation.'
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--demo', action='store_true')
    group.add_argument('--csv', help='CSV of real completed-day usage observations')
    args = parser.parse_args()
    result = evaluate_demo() if args.demo else {
        'mode': 'real_history', **train_real(args.csv)['metrics']
    }
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()

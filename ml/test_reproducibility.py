"""Guard the existing seeded demo workflow against accidental changes."""
import numpy as np
from model import features, synthetic, train_demo


def test_synthetic_data_is_repeatable():
    x1, y1 = synthetic()
    x2, y2 = synthetic()
    assert x1.shape == (1500, 7)
    np.testing.assert_array_equal(x1, x2)
    np.testing.assert_array_equal(y1, y2)


def test_demo_forest_is_repeatable():
    a, b = train_demo(), train_demo()
    assert a['mode'] == b['mode'] == 'synthetic_demo'
    assert a['model'].random_state == b['model'].random_state == 42
    samples = [features([20] * 14, 250, 7), features([0] * 14, 100, 2)]
    np.testing.assert_allclose(a['model'].predict(samples), b['model'].predict(samples))

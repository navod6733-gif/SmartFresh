"""Exercise invalid request fields before the prediction model runs."""
import pytest
from pydantic import ValidationError
from app import Input


@pytest.mark.parametrize('changes', [
    {'current_g': -1}, {'current_g': 5001}, {'current_g': float('nan')},
    {'days_left': -1}, {'days_left': 36501},
    {'history': [0] * 31}, {'history': [-1]}, {'history': [5001]},
    {'history': [float('inf')]}, {'history': ['not a number']},
])
def test_invalid_prediction_input(changes):
    payload = {'current_g': 250, 'days_left': 7, 'history': [10] * 14}
    payload.update(changes)
    with pytest.raises(ValidationError):
        Input(**payload)


def test_valid_boundary_input():
    request = Input(current_g=5000, days_left=30, history=[0, 5000] * 15)
    assert len(request.history) == 30

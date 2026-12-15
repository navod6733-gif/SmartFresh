from app import Input,predict,health
from model import features,synthetic
import pytest

def test_cold_start(): assert predict(Input(current_g=100,days_left=2,history=[]))['mode']=='insufficient_history'
def test_bounds():
    r=predict(Input(current_g=500,days_left=5,history=[25]*14));assert 0<=r['remaining_g']<=500;assert abs(r['remaining_g']+r['usage_g']-500)<.02;assert r['mode']=='synthetic_demo'
def test_long_horizon():assert predict(Input(current_g=100,days_left=90,history=[10]*14))['mode']=='unsupported_horizon'
def test_past():assert predict(Input(current_g=100,days_left=0,history=[]))['remaining_g']==100

def test_invalid():
    with pytest.raises(ValueError):Input(current_g=-2,days_left=3,history=[])
def test_features():assert len(features([20]*14,100,5))==7

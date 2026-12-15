from fastapi import FastAPI
from pydantic import BaseModel, Field, field_validator
import math, os
import joblib
from model import MODEL_PATH,features,train_demo
app=FastAPI(title='SmartFresh ML',version='1.0')
# No untrusted model uploads: only the local model artifact is loaded.
bundle=joblib.load(MODEL_PATH) if MODEL_PATH.exists() else (train_demo() if os.getenv('ALLOW_DEMO_MODEL','true').lower()=='true' else None)
class Input(BaseModel):
    current_g:float=Field(ge=0,le=5000,allow_inf_nan=False)
    days_left:int=Field(ge=0,le=36500)
    history:list[float]=Field(max_length=30)
    @field_validator('history')
    @classmethod
    def valid_history(cls,h):
        if any(not math.isfinite(x) or x<0 or x>5000 for x in h):raise ValueError('Invalid history values')
        return h
@app.get('/health')
def health():return {'status':'ok','mode':bundle['mode'] if bundle else 'untrained','metrics':bundle['metrics'] if bundle else None}
@app.post('/predict')
def predict(p:Input):
    if p.days_left>30:return {'mode':'unsupported_horizon','message':'Expiry is more than 30 days away. Prediction is available within a 30-day horizon.'}
    if p.days_left==0:return {'mode':'rule_only','days':0,'remaining_g':p.current_g,'usage_g':0,'risk':'High' if p.current_g>0 else 'Low','message':'Recorded expiry is today or past. No ML forecast was used.'}
    if len(p.history)<14:return {'mode':'insufficient_history','message':'Need 14 completed days of food usage history before a forecast. Continue recording confirmed use.'}
    if not bundle:return {'mode':'untrained','message':'Train the model with real daily observations before prediction.'}
    h=list(p.history); remaining=p.current_g
    for i in range(p.days_left):
        if remaining<=0:break
        use=min(remaining,max(0,float(bundle['model'].predict([features(h,remaining,p.days_left-i)])[0])))
        remaining-=use;h.append(use)
    ratio=remaining/max(p.current_g,1e-9);risk='High' if ratio>=.5 else 'Medium' if ratio>=.2 else 'Low'
    mode=bundle['mode'];message='DEMO ONLY: model trained on synthetic examples, not validated on real household data.' if mode=='synthetic_demo' else 'Estimate from trained historical usage model. Risk is based on predicted leftover proportion.'
    return {'mode':mode,'message':message,'remaining_g':round(remaining,2),'usage_g':round(p.current_g-remaining,2),'days':p.days_left,'risk':risk}

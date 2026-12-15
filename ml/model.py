"""Daily usage model. Synthetic demo data is never represented as real evaluation."""
import csv, json, os
from pathlib import Path
import numpy as np
from sklearn.ensemble import RandomForestRegressor
from sklearn.metrics import mean_absolute_error, mean_squared_error
import joblib
BASE=Path(__file__).resolve().parent
MODEL_PATH=Path(os.getenv('MODEL_PATH',str(BASE/'models'/'forest.joblib')))

def features(history,current,days):
    h=np.asarray(history[-14:],dtype=float)
    return [float(current), min(int(days),30), float(h[-3:].mean()), float(h[-7:].mean()), float(h.mean()), float(h.std()), float((h==0).mean())]

def synthetic():
    rng=np.random.default_rng(42); x=[];y=[]
    for _ in range(1500):
        rate=rng.uniform(3,180); hist=np.maximum(0,rng.normal(rate,rate*.35,14)); hist[rng.random(14)<.18]=0
        current=rng.uniform(20,3500); days=int(rng.integers(1,31)); future=max(0,rng.normal(rate,rate*.35)) if rng.random()>.18 else 0
        x.append(features(hist,current,days));y.append(min(current,future))
    return np.asarray(x),np.asarray(y)

def train_demo():
    x,y=synthetic();model=RandomForestRegressor(n_estimators=100,min_samples_leaf=5,random_state=42,n_jobs=1).fit(x,y)
    return {'model':model,'mode':'synthetic_demo','metrics':None}

def train_real(path):
    # Each CSV row is a full completed day of a particular food batch; do not include demo rows.
    from datetime import date, timedelta
    batches={}
    with open(path,newline='',encoding='utf-8-sig') as f:
        for r in csv.DictReader(f):
            if r.get('source','')!='real': continue
            d=date.fromisoformat(r['date']);g=float(r['start_g']);used=float(r['used_g']);left=int(r['days_left'])
            if not np.isfinite(g) or not np.isfinite(used) or g<0 or used<0 or used>g or left<0: raise ValueError('Invalid daily row')
            batch=batches.setdefault(r['batch_id'],{})
            if d in batch: raise ValueError('Duplicate batch/date')
            batch[d]=(g,used,left)
    records=[]
    for batch in batches.values():
        for d,(g,y,left) in sorted(batch.items()):
            days=[d-timedelta(days=i) for i in range(14,0,-1)]
            if all(i in batch for i in days): records.append((d,features([batch[i][1] for i in days],g,left),y))
    if len(records)<40: raise ValueError('Need at least 40 valid daily training examples after 14-day history windows.')
    dates=sorted(set(r[0] for r in records));cut=dates[int(len(dates)*.8)];train=[r for r in records if r[0]<cut];test=[r for r in records if r[0]>=cut]
    if len(train)<25 or len(test)<8: raise ValueError('Need more dated observations for a chronological holdout.')
    model=RandomForestRegressor(n_estimators=150,min_samples_leaf=3,random_state=42,n_jobs=1).fit([r[1] for r in train],[r[2] for r in train]); y=[r[2] for r in test];pred=model.predict([r[1] for r in test]); baseline=[min(r[1][0],r[1][3]) for r in test]
    metrics={'train_rows':len(train),'test_rows':len(test),'cutoff':str(cut),'mae_g':float(mean_absolute_error(y,pred)),'rmse_g':float(mean_squared_error(y,pred)**.5),'baseline_mae_g':float(mean_absolute_error(y,baseline))}
    return {'model':model,'mode':'real_history','metrics':metrics}

def save(bundle):
    MODEL_PATH.parent.mkdir(parents=True,exist_ok=True);joblib.dump(bundle,MODEL_PATH)
    print(json.dumps({'mode':bundle['mode'],'metrics':bundle['metrics'],'path':str(MODEL_PATH)},indent=2))

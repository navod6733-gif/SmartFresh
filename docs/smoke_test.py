"""Run against an already running stack. Creates a disposable test account and records."""
from urllib.request import Request,urlopen
import json,uuid,datetime
BASE='http://localhost:8080/api';token=''
def api(path,body=None,method=None):
    headers={'Content-Type':'application/json'}
    if token: headers['Authorization']='Bearer '+token
    data=None if body is None else json.dumps(body).encode()
    with urlopen(Request(BASE+path,data=data,headers=headers,method=method or ('POST' if body is not None else 'GET')),timeout=40) as r:return json.load(r)
assert api('/health')['status']=='ok'
account=api('/auth/register',{'name':'Smoke Test','email':f'test-{uuid.uuid4().hex[:10]}@example.test','password':'Local-test-123'});token=account['token'];s=api('/state');c=s['containers'][0]['id'];today=datetime.date.fromisoformat(s['today'])
f=api('/food',{'name':'Oats','category':'Grains','container_id':c,'purchase_date':str(today),'expiry_date':str(today+datetime.timedelta(days=1)),'initial_g':500,'low_g':100,'kcal':389,'protein':16.9,'carbs':66.3,'fat':6.9})['id'];api('/simulate/environment',{'temperature':29.5,'humidity':68});cmd=api('/dispense',{'food_id':f,'grams':50})['id'];api(f'/dispense/{cmd}/simulate',{});s=api('/state');assert s['foods'][0]['current_g']==450;assert s['movements'][0]['kind']=='pending';m=s['movements'][0]['id'];api(f'/movement/{m}/classify',{'kind':'consumed'});s=api('/state');assert s['movements'][0]['kind']=='consumed';assert s['alerts'];n=api('/nutrition?days=7')['today'];assert abs(n['kcal']-194.5)<.01;assert abs(n['protein']-8.45)<.01;assert api('/catalog?q=oats')['items'];assert api(f'/prediction/{f}')['mode']=='insufficient_history';assert api('/prediction/demo')['remaining_g']>=0;print('PASS: account, inventory, simulated DHT22, dispensing, consumption classification, expiry alerts, ML cold start and sample forecast')

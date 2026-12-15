import argparse
from model import train_demo,train_real,save
p=argparse.ArgumentParser();p.add_argument('--csv');p.add_argument('--demo',action='store_true');a=p.parse_args()
if bool(a.csv)==bool(a.demo):p.error('Choose --demo or --csv PATH')
save(train_demo() if a.demo else train_real(a.csv))

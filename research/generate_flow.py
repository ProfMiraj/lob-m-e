"""Seeded order-flow generator placeholder (T18). Deterministic by seed."""
import argparse, random
def main():
    p=argparse.ArgumentParser(); p.add_argument("--seed",type=int,default=42); p.add_argument("--count",type=int,default=10); a=p.parse_args()
    rng=random.Random(a.seed)
    for i in range(a.count):
        print(i, rng.choice(["BUY","SELL"]), rng.randint(9900,10100), rng.randint(1,100))
if __name__=="__main__": main()

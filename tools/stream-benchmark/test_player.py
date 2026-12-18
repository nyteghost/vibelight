from player import phase_at, summary
assert [phase_at(t) for t in (0,19999,20000,39999,40000,59999,60000)] == [0,0,1,1,2,2,3]
steady = [i*1000/60 for i in range(600)]
assert summary(steady)["cadence_ok"]
assert not summary(steady[:120])["cadence_ok"]
assert not summary([])["cadence_ok"]
assert not summary(steady[:300]+[x+500 for x in steady[300:]])["cadence_ok"]

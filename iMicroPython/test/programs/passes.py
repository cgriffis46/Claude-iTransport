import plc
# Ten passes; passes 3, 4 and 5 do slow work (the test's "slow" tag moves
# its clock 30 ms per read). Each pass sleeps 100 ms, which isn't counted.
for i in range(10):
    if 3 <= i <= 5:
        plc.read("slow")
    plc.cycle()
    plc.sleep_ms(100)

import plc
# Counts passes into a tag, sleeping 5 ms a pass, for ever.
n = plc.Tag("count")
while True:
    n.set(n.get() + 1)
    plc.cycle()
    plc.sleep_ms(5)

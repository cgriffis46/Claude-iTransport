import plc
# One sleep of 200 ms, timed by the program's own clock.
t = plc.ticks_ms()
plc.sleep_ms(200)
print("slept", plc.ticks_diff(plc.ticks_ms(), t))

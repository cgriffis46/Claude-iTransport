import plc
t = plc.ticks_ms()
print("ticks", t, plc.ticks_diff(5, 0x3FFFFFF0), plc.ticks_diff(0x3FFFFFF0, 5), plc.ticks_diff(t, t))

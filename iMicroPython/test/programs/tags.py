import plc

count = plc.Tag("count")
setp = plc.Tag("setpoint")
run = plc.Tag("run")
print("read", count.get(), setp.get(), run.get(), plc.read("broken"), plc.read("nope"))
print("types", type(count.get()).__name__, type(setp.get()).__name__)
print("big", plc.Tag("big").get())
print("set", count.set(count.get() + 1), setp.set(0.1), run.set(True), plc.write("ro", 5))
print("set big", plc.write("big", 2 ** 50 + 1))
try:
    plc.write("count", 2 ** 60)
except OverflowError as e:
    print("overflow", e)
try:
    count.set("five")
except TypeError as e:
    print("typeerror", e)
try:
    plc.Tag("missing")
except ValueError as e:
    print("valueerror", e)
print("write unknown", plc.write("missing", 1))
print(repr(count), count.name())

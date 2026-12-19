import barcode, re

want = re.compile(r"^\d{13}$")
first = None
while True:
    c = barcode.next(500)
    if c is None:
        break
    print("code", c.format, c.text, c.seq, c.trigger, c.t_ms, c.utc_ms, c.truncated)
    if first is None:
        first = c
        print(repr(c))
    if want.match(c.text):
        print("accept", barcode.accept(c, "ean"))
print("again", barcode.accept(first))
print("poll", barcode.next(0))
try:
    first.text = "x"
except AttributeError:
    print("read only")
try:
    barcode.accept("4006381333931")
except TypeError as e:
    print("typeerror", e)
try:
    barcode.accept(first, "x" * 33)
except ValueError as e:
    print("valueerror", e)

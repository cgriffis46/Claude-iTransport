# re_check_host's program: each "code" is a case, the pattern in format and
# the subject in text. One line a case: E <reason>, B (the budget or the
# stack stopped it), or M <match> <search>, each "-" or the span of every
# group, as test/re_check.py prints CPython's.
import barcode, re


def spans(m):
    if m is None:
        return "-"
    n = len(m.groups()) + 1
    return ",".join("%d:%d" % m.span(i) for i in range(n))


while True:
    c = barcode.next(0)
    if c is None:
        break
    try:
        r = re.compile(c.format)
    except ValueError as e:
        print("E", e)
        continue
    try:
        print("M", spans(r.match(c.text)), spans(r.search(c.text)))
    except RuntimeError:
        print("B")

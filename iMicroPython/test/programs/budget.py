import re

r = re.compile(r"^(a|aa)*$")
try:
    r.match("a" * 40 + "b")
    print("no budget")
except RuntimeError as e:
    print("budget", e)
print("still", r.match("aaaa") is not None)
try:
    re.match(r"(a*)*b", "c")
    print("no budget")
except RuntimeError as e:
    print("empty loop", type(e).__name__)

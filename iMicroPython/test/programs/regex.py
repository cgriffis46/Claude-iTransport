import re

print("ean", re.match(r"^\d{13}$", "4006381333931") is not None, re.match(r"^\d{13}$", "400638133393") is None)
r = re.compile(r"^(\d{2})-([A-Z]{2,4})(\d{0,3})$")
m = r.match("12-ABC7")
print("groups", m.groups(), m.span(2), m.start(3), m.end(0))
print("range", [r.match(s) is not None for s in ("12-AB", "12-ABCD123", "12-A", "12-ABCDE", "12-AB1234")])
print("open", re.match(r"^a{2,}$", "aaaa") is not None, re.match(r"^a{2,}$", "a") is not None)
print("lazy", re.match(r"(a{1,3}?)", "aaa").group(1), re.match(r"(a{1,3})", "aaa").group(1))
print("inside", re.match(r"(\d{3})", "1234").group(1))
print("literal", re.match(r"^a{}b{x}$", "a{}b{x}") is not None)
print("search", re.search(r"\d{4}", "lot AB1234X").group(0))
print("sub", re.sub(r"\d{3}", "#", "1234567"))
print("split", re.compile(r"[,;]").split("a,b;c"))
print("gs1", re.match(r"^\(01\)\d{14}\(17\)\d{6}\(10\)[0-9A-Za-z]{1,20}$",
                      "(01)09506000134352(17)201225(10)ABC123") is not None)
for bad in ("{3}", "a{2}*", "a**", "(a){1,2}", "(a){3}", "a{3,1}", "a{1001}", "(?=a)", "(a", "a)", "[ab", "a\\"):
    try:
        re.compile(bad)
        print("accepted", bad)
    except ValueError as e:
        print("refused", bad, e)

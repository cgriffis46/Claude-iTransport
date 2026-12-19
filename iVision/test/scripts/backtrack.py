# A pattern that backtracks without end on a miss: the step budget stops each
# match, the program catches it and carries on.
import barcode, re

bad = re.compile(r"^(\d|\d\d)*$")
while True:
    code = barcode.next()
    try:
        if bad.match(code.text):
            barcode.accept(code, "digits")
    except RuntimeError as e:
        print("gave up on", code.text, e)

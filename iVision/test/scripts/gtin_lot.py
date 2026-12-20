# Sends on GTINs (12 to 14 digits: UPC-A, EAN-13, ITF-14) and box or pallet
# labels; everything else stays here.
import barcode, re

gtin = re.compile(r"^\d{12,14}$")
lot = re.compile(r"^(?:BOX|PALLET)-\d{1,4}")

while True:
    code = barcode.next()
    if gtin.match(code.text):
        barcode.accept(code, "gtin")
    elif lot.match(code.text):
        barcode.accept(code, "lot")
    else:
        print("passed over", code.format, code.text)

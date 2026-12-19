import barcode
try:
    barcode.next(10)
except RuntimeError as e:
    print("runtimeerror", e)

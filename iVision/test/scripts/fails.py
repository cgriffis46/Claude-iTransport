# Accepts the first code, then fails: the node must stop sending reads.
import barcode

barcode.accept(barcode.next())
print(1 / 0)

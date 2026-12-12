# Output, arithmetic, a few core types.
total = sum(x * x for x in range(10))
print("hello", total, 7 / 2, 2 ** 40, [1, 2][::-1], {"a": 1}["a"])
print("f-string {}".format(1.5), f"{total:04d}")

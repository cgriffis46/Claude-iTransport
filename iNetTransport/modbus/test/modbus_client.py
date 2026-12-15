#!/usr/bin/env python3
"""An independent Modbus TCP client for xModbusTcpServer_test: pymodbus
(not our codec) reads the test's map and prints what it got, one
"key value" line each, for the C++ test to compare.

    python3 modbus_client.py <port>
"""
import sys

from pymodbus.client import ModbusTcpClient


def main():
    port = int(sys.argv[1])
    c = ModbusTcpClient("127.0.0.1", port=port, timeout=3, retries=0)
    if not c.connect():
        print("connect FAIL")
        return 1
    print("connect ok")

    r = c.read_input_registers(0, count=9, device_id=1)
    if r.isError():
        print("ir ERROR", r)
    else:
        regs = r.registers
        f = c.convert_from_registers(regs[0:2], data_type=c.DATATYPE.FLOAT32)
        print("t_c %.3f" % f)
        print("rh_x10 %d" % c.convert_from_registers(regs[2:3], data_type=c.DATATYPE.INT16))
        print("count %d" % c.convert_from_registers(regs[3:4], data_type=c.DATATYPE.UINT16))
        print("big %d" % c.convert_from_registers(regs[4:6], data_type=c.DATATYPE.INT32))
        print("ubig %d" % c.convert_from_registers(regs[6:8], data_type=c.DATATYPE.UINT32))
        print("run_reg %d" % regs[8])

    r = c.read_coils(0, count=3, device_id=1)
    print("coils " + ("ERROR" if r.isError() else "".join("1" if b else "0" for b in r.bits[:3])))
    r = c.read_discrete_inputs(10, count=1, device_id=1)
    print("door " + ("ERROR" if r.isError() else ("1" if r.bits[0] else "0")))
    r = c.read_holding_registers(100, count=1, device_id=1)
    print("sp " + ("ERROR" if r.isError() else
                   str(c.convert_from_registers(r.registers, data_type=c.DATATYPE.INT16))))

    # Refused: a write (exception 01), an unmapped address (02), too many (03).
    r = c.write_register(100, 7, device_id=1)
    print("write_ex %s" % (r.exception_code if r.isError() else "accepted"))
    r = c.read_input_registers(9, count=1, device_id=1)
    print("gap_ex %s" % (r.exception_code if r.isError() else "answered"))
    try:
        r = c.read_holding_registers(100, count=126, device_id=1)
        print("qty_ex %s" % (r.exception_code if r.isError() else "answered"))
    except Exception as e:   # newer pymodbus may refuse 126 itself
        print("qty_ex client-refused %s" % type(e).__name__)

    # The connection still works after the exceptions.
    r = c.read_holding_registers(100, count=1, device_id=1)
    print("after " + ("ERROR" if r.isError() else "ok"))
    c.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())

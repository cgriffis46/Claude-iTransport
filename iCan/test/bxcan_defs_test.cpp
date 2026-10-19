// bxcan_defs_test: every "#define CAN_..." line in the stand-in
// test/stm32/sim/stm32l4xx.h is in ST's stm32l476xx.h, unchanged.
//   bxcan_defs_test <stand-in stm32l4xx.h> <cmsis_device_l4/Include/stm32l476xx.h>
#include <cstdio>
#include <fstream>
#include <set>
#include <string>

int main(int argc, char** argv) {
	if (argc != 3) { std::fprintf(stderr, "usage: bxcan_defs_test <stand-in> <stm32l476xx.h>\n"); return 2; }
	std::set<std::string> st;
	std::ifstream dev(argv[2]);
	std::string line;
	while (std::getline(dev, line)) if (line.rfind("#define CAN_", 0) == 0) st.insert(line);
	std::ifstream ours(argv[1]);
	int n = 0, bad = 0;
	while (std::getline(ours, line)) {
		if (line.rfind("#define CAN_", 0) != 0) continue;
		++n;
		if (!st.count(line)) { ++bad; std::printf("  not in ST's header: %s\n", line.c_str()); }
	}
	std::printf("%d CAN defines in the stand-in, %d not as in ST's stm32l476xx.h\n", n, bad);
	const bool ok = n > 200 && bad == 0;
	std::printf("\n%s\n", ok ? "all passed" : "FAILED");
	return ok ? 0 : 1;
}

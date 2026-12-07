/*
 * SimQuadSpi.cpp
 *
 *  See SimQuadSpi.h: the peripheral, the access trap that puts it under
 *  ST's HAL, and the HAL functions the QSPI driver calls from elsewhere.
 */
#include "SimQuadSpi.h"
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <ucontext.h>
#include "stm32l4xx_hal.h"

#if !defined(__x86_64__) || !defined(__linux__)
#error "SimQuadSpi's access trap is written for x86-64 Linux"
#endif

namespace {
sim::QuadSpi* g_active = nullptr;
uint8_t* g_page = nullptr;
int g_pendingWrite = -1;   // the register a single-stepped instruction writes

constexpr uint32_t kTef = 1u << 0, kTcf = 1u << 1, kFtf = 1u << 2, kSmf = 1u << 3, kTof = 1u << 4, kBusy = 1u << 5;
constexpr uint32_t kEn = 1u << 0, kAbort = 1u << 1;
constexpr uint32_t kApms = 1u << 22, kPmm = 1u << 23;
constexpr unsigned long long kTrapFlag = 0x100;

void guard(bool open) { mprotect(g_page, 4096, open ? (PROT_READ | PROT_WRITE) : PROT_NONE); }

void onFault(int, siginfo_t* si, void* ctx) {
	ucontext_t* uc = static_cast<ucontext_t*>(ctx);
	const uint8_t* a = static_cast<const uint8_t*>(si->si_addr);
	if (g_active == nullptr || g_page == nullptr || a < g_page || a >= g_page + 4096) {
		std::fprintf(stderr, "SimQuadSpi: a real segmentation fault at %p\n", si->si_addr);
		std::_Exit(139);
	}
	const uint32_t idx = static_cast<uint32_t>(a - g_page) / 4;
	const bool isWrite = (uc->uc_mcontext.gregs[REG_ERR] & 2) != 0;
	guard(true);
	uint32_t* slot = reinterpret_cast<uint32_t*>(g_page) + idx;
	if (isWrite) {
		// Its present value first, for an instruction that reads and writes.
		*slot = idx == 8 ? 0u : g_active->read(idx);   // DR: no byte taken from the FIFO
		g_pendingWrite = static_cast<int>(idx);
	} else {
		*slot = g_active->read(idx);
		g_pendingWrite = -1;
	}
	uc->uc_mcontext.gregs[REG_EFL] |= kTrapFlag;
}

void onStep(int, siginfo_t*, void* ctx) {
	ucontext_t* uc = static_cast<ucontext_t*>(ctx);
	uc->uc_mcontext.gregs[REG_EFL] &= ~kTrapFlag;
	if (g_pendingWrite >= 0) {
		const uint32_t v = reinterpret_cast<uint32_t*>(g_page)[g_pendingWrite];
		const int idx = g_pendingWrite;
		g_pendingWrite = -1;
		g_active->write(static_cast<uint32_t>(idx), v);
	}
	guard(false);
}

void install() {
	if (g_page != nullptr) return;
	void* p = mmap(nullptr, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (p == MAP_FAILED) std::abort();
	g_page = static_cast<uint8_t*>(p);
	struct sigaction sa;
	std::memset(&sa, 0, sizeof sa);
	sa.sa_flags = SA_SIGINFO;
	sigemptyset(&sa.sa_mask);
	sa.sa_sigaction = onFault;
	sigaction(SIGSEGV, &sa, nullptr);
	sa.sa_sigaction = onStep;
	sigaction(SIGTRAP, &sa, nullptr);
}
}  // namespace

extern "C" {
QUADSPI_TypeDef* g_simQuadspi = nullptr;
}

namespace sim {

QuadSpi::QuadSpi(SimQspiChip& chip, const uint64_t& nowUs, uint32_t hclkHz) : chip_(chip), now_(nowUs), hclk_(hclkHz) {
	install();
	g_active = this;
	g_simQuadspi = reinterpret_cast<QUADSPI_TypeDef*>(g_page);
	guard(false);
}

QuadSpi::~QuadSpi() {
	if (g_active == this) g_active = nullptr;
}

bool QuadSpi::busy() const {
	return op_ != Op::None || lingering_ || (fmode() == 1 && !fifo_.empty());
}

uint32_t QuadSpi::status() const {
	uint32_t s = flags_;
	const uint32_t level = static_cast<uint32_t>(fifo_.size());
	const uint32_t thr = threshold();
	if (fmode() == 1 || op_ == Op::Read || lingering_) {
		if (level >= thr || (op_ != Op::Read && level > 0)) s |= kFtf;
	} else if (fmode() == 0 && dmode() != 0) {
		const uint32_t total = op_ == Op::Write ? total_ : r_[DLR] + 1;
		const uint32_t taken = op_ == Op::Write ? moved_ : 0;
		const bool wanted = total > taken + level;
		if (wanted && 16 - level >= thr) s |= kFtf;
	}
	if (busy()) s |= kBusy;
	return s | (level << 8);
}

bool QuadSpi::irqPending() const {
	const uint32_t s = status(), cr = r_[CR];
	return ((s & kTef) && (cr & (1u << 16))) || ((s & kTcf) && (cr & (1u << 17))) || ((s & kFtf) && (cr & (1u << 18))) ||
	       ((s & kSmf) && (cr & (1u << 19))) || ((s & kTof) && (cr & (1u << 20)));
}

QspiCommand QuadSpi::command() const {
	const uint32_t ccr = r_[CCR];
	auto lines = [](uint32_t m) -> uint8_t { return m == 0 ? 0 : m == 1 ? 1 : m == 2 ? 2 : 4; };
	QspiCommand c;
	c.instruction = static_cast<uint8_t>(ccr & 0xFF);
	c.instructionLines = lines((ccr >> 8) & 3);
	c.addressLines = lines((ccr >> 10) & 3);
	c.addressBytes = static_cast<uint8_t>(((ccr >> 12) & 3) + 1);
	c.address = r_[AR];
	c.altLines = lines((ccr >> 14) & 3);
	c.altBytes = static_cast<uint8_t>(((ccr >> 16) & 3) + 1);
	c.alt = r_[ABR];
	c.dummyCycles = static_cast<uint8_t>((ccr >> 18) & 0x1F);
	c.dataLines = lines((ccr >> 24) & 3);
	return c;
}

uint64_t QuadSpi::headerCycles() const {
	const QspiCommand c = command();
	uint64_t n = c.instructionLines ? 8 / c.instructionLines : 0;
	if (c.addressLines) n += 8u * c.addressBytes / c.addressLines;
	if (c.altLines) n += 8u * c.altBytes / c.altLines;
	return n + c.dummyCycles;
}

uint64_t QuadSpi::byteCycles() const {
	const QspiCommand c = command();
	return c.dataLines ? 8 / c.dataLines : 0;
}

// In nanoseconds: a byte on four lines at 40 MHz is 50 ns.
uint64_t QuadSpi::cyclesNs(uint64_t cycles) const {
	return cycles * 1000000000ull / clockHz();
}

void QuadSpi::maybeStart(int trigger) {
	if (busy() || fmode() == 3) return;
	const int wanted = (fmode() == 0 && dmode() != 0) ? DR : admode() != 0 ? AR : CCR;
	if (trigger == wanted) start();
}

void QuadSpi::start() {
	if (!(r_[CR] & kEn)) {
		++startsWhileDisabled;
		return;
	}
	++commands;
	const QspiCommand c = command();
	const uint32_t fsize = (r_[DCR] >> 16) & 0x1F;
	if (c.addressLines && fmode() != 2 && (r_[AR] >> (fsize + 1)) != 0) {
		flags_ |= kTef;
		++transferErrors;
		return;
	}
	failThis_ = failNext;
	failNext = false;
	moved_ = 0;
	data_.clear();
	total_ = dmode() ? r_[DLR] + 1 : 0;
	nextAt_ = now_ * 1000 + cyclesNs(headerCycles());
	if (dmode() == 0) {
		op_ = Op::NoData;
		chip_.transact(c, nullptr, 0, true, clockHz());
	} else if (fmode() == 1) {
		op_ = Op::Read;
		data_.assign(total_, 0xFF);
		chip_.transact(c, data_.data(), total_, false, clockHz());
		nextAt_ += cyclesNs(byteCycles());
	} else if (fmode() == 2) {
		op_ = Op::Poll;
		total_ = 1;
		nextAt_ += cyclesNs(byteCycles());
	} else {
		op_ = Op::Write;
		nextAt_ += cyclesNs(byteCycles());
	}
}

void QuadSpi::finish() {
	op_ = Op::None;
	if (failThis_) {
		failThis_ = false;
		flags_ |= kTef;
		++transferErrors;
		fifo_.clear();
		return;
	}
	flags_ |= kTcf;
}

void QuadSpi::abortNow() {
	++aborts;
	op_ = Op::None;
	lingering_ = false;
	failThis_ = false;
	fifo_.clear();
	flags_ |= kTcf;
}

void QuadSpi::step() {
	if (hang) return;
	const uint64_t now = now_ * 1000;
	switch (op_) {
		case Op::None:
			break;
		case Op::NoData:
			if (nextAt_ <= now) finish();
			break;
		case Op::Read:
			while (moved_ < total_ && fifo_.size() < 16 && nextAt_ <= now) {
				fifo_.push_back(data_[moved_++]);
				nextAt_ += cyclesNs(byteCycles());
			}
			if (fifo_.size() >= 16 && nextAt_ < now) nextAt_ = now;   // the clock waits for room
			if (moved_ == total_) {
				finish();
				if (readErratum && !(flags_ & kTef)) {
					lingering_ = true;
					for (int i = 0; i < 2 && fifo_.size() < 16; ++i) {
						fifo_.push_back(0xEE);
						++erratumBytes;
					}
				}
			}
			break;
		case Op::Write:
			while (moved_ < total_ && !fifo_.empty() && nextAt_ <= now) {
				data_.push_back(fifo_.front());
				fifo_.pop_front();
				++moved_;
				nextAt_ += cyclesNs(byteCycles());
			}
			if (fifo_.empty() && nextAt_ < now) nextAt_ = now;   // the clock waits for data
			if (moved_ == total_) {
				chip_.transact(command(), data_.data(), data_.size(), true, clockHz());
				finish();
			}
			break;
		case Op::Poll:
			while (op_ == Op::Poll && nextAt_ <= now) {
				uint8_t b = 0xFF;
				chip_.transact(command(), &b, 1, false, clockHz());
				++polls;
				r_[DR] = b;
				const uint32_t mask = r_[PSMKR] & 0xFF, match = r_[PSMAR] & 0xFF;
				const bool hit = (r_[CR] & kPmm) ? ((~(b ^ match)) & mask) != 0 : ((b ^ match) & mask) == 0;
				if (hit) {
					flags_ |= kSmf;
					if (r_[CR] & kApms) {
						op_ = Op::None;
						break;
					}
				}
				nextAt_ += cyclesNs(headerCycles() + byteCycles() + (r_[PIR] & 0xFFFF));
			}
			break;
	}
}

uint32_t QuadSpi::read(uint32_t idx) {
	step();
	switch (idx) {
		case SR: return status();
		case FCR: return 0;
		case DR:
			if (fmode() == 2) return r_[DR];
			if (fifo_.empty()) {
				++drUnderruns;
				return 0;
			} else {
				const uint8_t b = fifo_.front();
				fifo_.pop_front();
				return b;
			}
		default:
			return idx < NREGS ? r_[idx] : 0;
	}
}

void QuadSpi::write(uint32_t idx, uint32_t v) {
	switch (idx) {
		case CR:
			r_[CR] = v & ~kAbort;
			if (v & kAbort) abortNow();
			break;
		case FCR:
			flags_ &= ~(v & (kTef | kTcf | kSmf | kTof));
			break;
		case SR:
			break;
		case DLR: case CCR: case AR: case ABR:
			if (busy()) {
				// ST's QSPI_Config clears AR after the CCR of a command
				// without an address, which has already started it; and
				// Receive_IT writes AR back after switching to read mode.
				++ignoredWrites;
				if (!(idx == AR && admode() == 0)) ++ignoredOther;
				break;
			}
			r_[idx] = v;
			if (idx == CCR || idx == AR) maybeStart(static_cast<int>(idx));
			break;
		case DR:
			if (fmode() == 0 && dmode() != 0) {
				if (fifo_.size() >= 16) {
					++drOverruns;
					break;
				}
				fifo_.push_back(static_cast<uint8_t>(v));   // the HAL writes DR a byte at a time
				if (op_ == Op::None) maybeStart(DR);
			}
			break;
		default:
			if (idx < NREGS) r_[idx] = v;
			break;
	}
}

}  // namespace sim

// ---- the HAL's other functions ----

extern uint64_t g_simUs;   // the test's clock

// Each call takes 10 us, so a HAL busy-wait ends by its timeout even when
// the peripheral never answers.
extern "C" uint32_t HAL_GetTick(void) {
	g_simUs += 10;
	return static_cast<uint32_t>(g_simUs / 1000);
}

extern "C" HAL_StatusTypeDef HAL_DMA_Init(DMA_HandleTypeDef*) { std::abort(); }
extern "C" HAL_StatusTypeDef HAL_DMA_Start_IT(DMA_HandleTypeDef*, uint32_t, uint32_t, uint32_t) { std::abort(); }
extern "C" HAL_StatusTypeDef HAL_DMA_Abort(DMA_HandleTypeDef*) { std::abort(); }
extern "C" HAL_StatusTypeDef HAL_DMA_Abort_IT(DMA_HandleTypeDef*) { std::abort(); }

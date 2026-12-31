#include "IO/DeviceWorkBudget.h"
#include "Core/TexturePreparation.h"
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <new>

using namespace ParaEngine;

static void Check(bool ok, const char* message)
{
	if (!ok)
	{
		std::fprintf(stderr, "FAIL %s\n", message);
		std::exit(1);
	}
}

struct Request
{
	DeviceWork::Time m_deviceQueuedUs;
	int costUs;
	int order;
	bool prepared;
};

struct Queue
{
	std::deque<Request> jobs;
	Request current{};
	bool try_pop(Request*& out)
	{
		if (jobs.empty()) return false;
		current = jobs.front();
		jobs.pop_front();
		out = &current;
		return true;
	}
};

int main()
{
	using namespace DeviceWork;
	Check(ParseBudgetMs("0") == 0 && ParseBudgetMs("2") == 2 && ParseBudgetMs("4") == 4 &&
		ParseBudgetMs("8") == 8 && ParseBudgetMs("40") == 0 && ParseBudgetMs("-2") == 0 &&
		ParseBudgetMs(nullptr) == 0, "trial budget parsing");
	for (int ms : { 2, 4, 8 })
	{
		Queue queue;
		Time clockUs = 3000;
		int completed = 0;
		for (int i = 0; i < 12; ++i)
			queue.jobs.push_back({ 1000, i ? 1000 : 58000, i });
		auto now = [&] { return clockUs; };
		auto process = [&](Request* job) {
			Check(job->order == completed++, "FIFO job lost, repeated or reordered");
			clockUs += job->costUs;
		};
		const auto first = Drain<Request*>(queue, 100, ms, true, process, now);
		Check(first.count == 1 && first.hitBudget && first.headWaitUs == 2000 &&
			first.slowestUs == 58000 && first.elapsedUs == 58000, "long job progresses, reports and yields");
		const auto next = Drain<Request*>(queue, 100, ms, false, process, now);
		Check(next.count == ms && next.hitBudget, "exact boundary without trace");
		const auto countOnly = Drain<Request*>(queue, 1, 0, false, process, [&] {
			Check(false, "untimed drain read clock");
			return Time(0);
		});
		Check(countOnly.count == 1, "count ceiling");
		const auto wait = Drain<Request*>(queue, 100000, 0, true, process, now);
		Check(wait.count == 10 - ms && !wait.hitBudget && completed == 12, "explicit drain");
		Check(!Drain<Request*>(queue, 100, ms, true, process, now).count, "empty frame");
	}

	Check(GuardPreparedUploads(nullptr, true) && !GuardPreparedUploads(nullptr, false) &&
		!GuardPreparedUploads("0", true) && !GuardPreparedUploads("4", true) &&
		!GuardPreparedUploads("invalid", true), "automatic budget only without an override");
	{
		Queue queue;
		Time clockUs = 0;
		int completed = 0;
		auto now = [&] { return clockUs; };
		auto process = [&](Request* job) {
			Check(job->order == completed++, "prepared jobs preserve FIFO");
			clockUs += job->costUs;
			job->prepared = false; // processing can release the texture
		};
		auto prepared = +[](Request* const& job) { return job->prepared; };
		queue.jobs = {{0, 158889, 0, true}, {0, 93412, 1, true}, {0, 70000, 2, true}};
		const auto first = Drain<Request*>(queue, 100, 0, true, process, now, prepared);
		Check(first.count == 1 && first.hitBudget && first.effectiveBudgetMs == 2 &&
			first.elapsedUs == 158889 && queue.jobs.size() == 2, "slow upload yields before next pop");
		const auto next = Drain<Request*>(queue, 100, 0, false, process, now, prepared);
		Check(next.count == 1 && next.hitBudget && queue.jobs.size() == 1, "also without tracing");
		Drain<Request*>(queue, 100, 0, false, process, now, prepared);
		Check(completed == 3 && clockUs == 322301, "same total work over three ticks");
		queue.jobs = {{0, 9000, 3, false}, {0, 8000, 4, false}};
		Check(Drain<Request*>(queue, 100, 0, false, process, now, prepared).count == 2,
			"unrelated jobs keep count policy");
		queue.jobs = {{0, 200, 5, false}, {0, 900, 6, true}, {0, 900, 7, true},
			{0, 4000, 8, true}, {0, 4000, 9, true}};
		Check(Drain<Request*>(queue, 100, 0, false, process, now, prepared).count == 3,
			"fast uploads share the budget including preceding work");
		Check(Drain<Request*>(queue, 100, 0, false, process, now).count == 2 && completed == 10,
			"explicit drain completes remaining textures");
	}

	using namespace TexturePreparation;
#if defined(_WIN32) && !defined(NPLRUNTIME_SERVER)
	Check(!DefaultEnabled(0) && !DefaultEnabled(3) && DefaultEnabled(4) && DefaultEnabled(20),
		"Windows desktop background preparation starts at four logical processors");
#else
	Check(!DefaultEnabled(20), "other platforms keep opt-in preparation");
#endif
	constexpr std::size_t MiB = 1024u * 1024;
#if defined(_WIN32) && !defined(_WIN64)
	Check(ConcurrentBytes == 40 * MiB, "Win32 concurrent texture budget");
#else
	Check(ConcurrentBytes == 64 * MiB, "standard concurrent texture budget");
#endif
	unsigned char header[33] = { 137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R' };
	header[18] = header[22] = 8; // 2048 x 2048
	const auto bytes = PngReservation(header, sizeof(header));
	Check(bytes == 20 * 1024 * 1024 && PngReservation(header, 24) == 0, "PNG preflight");
	header[18] = 0;
	Check(!PngReservation(header, sizeof(header)), "zero width");
	header[16] = 255;
	Check(!PngReservation(header, sizeof(header)), "oversized width");
	header[16] = 0;
	header[18] = header[22] = 1;
	Check(!PngReservation(header, sizeof(header)), "small image");
	{
		Reservation a, b, c;
		Check(a.Begin(bytes) && b.Begin(bytes) && !c.Begin(bytes), "two concurrent 2048 textures");
		a.EndProcessing();
		b.EndProcessing();
		if (ConcurrentBytes >= 3 * bytes)
		{
			Reservation d;
			Check(c.Begin(bytes) && !d.Begin(bytes) && Reservation::PendingBytes() == 3 * bytes,
				"three pending 2048 textures fit the standard budget");
		}
		else
			Check(!c.Begin(1) && Reservation::PendingBytes() == 2 * bytes, "Win32 pending byte cap");
	}
	Check(!Reservation::PendingBytes(), "cancelled request releases all reservations");
	try
	{
		Reservation active;
		Check(active.Begin(bytes), "reserve before worker allocation");
		throw std::bad_alloc();
	}
	catch (const std::bad_alloc&)
	{
		Reservation next, second;
		Check(!Reservation::PendingBytes() && next.Begin(bytes) && second.Begin(bytes),
			"allocation failure frees both worker slot and reserved bytes");
	}

	{
		Reservation a, b, c;
		Check(a.Begin(bytes / 2) && b.Begin(bytes / 2) && !c.Begin(bytes / 2), "worker cap below byte cap");
		a.EndProcessing();
		Check(c.Begin(bytes), "worker released when queued");
	}
	header[18] = header[22] = 12; // 3072 x 3072, above the Win32 concurrent cap
	const auto large = PngReservation(header, sizeof(header));
	Check(large == 45 * MiB && MaxBytes == 64 * MiB, "large PNG stays eligible for worker preparation");
	{
		Reservation single, other;
		if (large > ConcurrentBytes)
		{
			Check(other.Begin(1) && !single.Begin(large), "Win32 oversized request needs an empty pool");
			other.EndProcessing(0);
		}
		Check(!single.Begin(MaxBytes + 1) && other.Begin(bytes) && !single.Begin(large),
			"large reservation waits for the existing budget to drain");
		other.EndProcessing(0);
		Check(single.Begin(large) && !other.Begin(bytes), "large request can run alone");
		single.EndProcessing();
		Check(!other.Begin(bytes) && Reservation::PendingBytes() == large, "queued pixels retain their budget");
		if (large > ConcurrentBytes)
			Check(!other.Begin(1), "Win32 oversized reservation stays exclusive");
		single.EndProcessing(bytes);
		Check(other.Begin(bytes) && Reservation::PendingBytes() == 2 * bytes,
			"returning unused space admits another 2048 texture");
	}
	Check(!Reservation::PendingBytes(), "exclusive reservation released");
	std::puts("PASS device queue budgets 2/4/8, FIFO, explicit drain, clocks, texture limits and cancellation");
}

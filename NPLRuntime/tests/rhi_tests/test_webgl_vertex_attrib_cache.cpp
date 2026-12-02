#include "WebGLVertexAttribCache.h"
#include <cstdio>
#include <cstdlib>

using ParaEngine::WebGLVertexAttribCache;
using ParaEngine::WebGLVertexAttribKey;

static void Check(bool condition, const char* message)
{
	if (!condition)
	{
		std::fprintf(stderr, "%s\n", message);
		std::exit(1);
	}
}

static void CheckChange(const WebGLVertexAttribKey& original, const WebGLVertexAttribKey& changed,
	const char* message)
{
	WebGLVertexAttribCache cache;
	Check(cache.NeedsSubmission(3, original), "first submission skipped");
	Check(!cache.NeedsSubmission(3, original), "identical submission repeated");
	Check(cache.NeedsSubmission(3, changed), message);
	Check(!cache.NeedsSubmission(3, changed), "changed submission was not recorded");
	Check(cache.NeedsSubmission(3, original), "restoring original state was skipped");
}

int main()
{
	// A VBO-backed position attribute with a nonzero stride and byte offset.
	const WebGLVertexAttribKey position = { 7, 3, 0x1406, 0, 32, 8 };
	auto changed = position;
	changed.buffer++;
	CheckChange(position, changed, "buffer change skipped");
	changed = position;
	changed.components = 2;
	CheckChange(position, changed, "component count change skipped");
	changed = position;
	changed.type = 0x1401;
	CheckChange(position, changed, "type change skipped");
	changed = position;
	changed.normalized = 1;
	CheckChange(position, changed, "normalization change skipped");
	changed = position;
	changed.stride = 20;
	CheckChange(position, changed, "stride change skipped");
	changed = position;
	changed.offset = 0;
	CheckChange(position, changed, "offset change skipped");

	WebGLVertexAttribCache cache;
	auto otherBuffer = position;
	otherBuffer.buffer++;
	Check(cache.NeedsSubmission(0, position), "slot 0 first submission skipped");
	Check(cache.NeedsSubmission(15, position), "slot 15 incorrectly shared slot 0 state");
	Check(cache.NeedsSubmission(1, otherBuffer), "second buffer first submission skipped");
	cache.ForgetBuffer(position.buffer);
	Check(cache.NeedsSubmission(0, position), "deleted buffer reused in slot 0");
	Check(cache.NeedsSubmission(15, position), "deleted buffer reused in slot 15");
	Check(!cache.NeedsSubmission(1, otherBuffer), "unrelated buffer invalidated");

	cache.Invalidate();
	Check(cache.NeedsSubmission(0, position), "slot 0 remained valid after reset");
	Check(cache.NeedsSubmission(1, otherBuffer), "slot 1 remained valid after reset");
	Check(cache.NeedsSubmission(15, position), "slot 15 remained valid after reset");

	auto clientPointer = position;
	clientPointer.buffer = 0;
	Check(cache.NeedsSubmission(0, clientPointer), "zero buffer submission skipped");
	Check(cache.NeedsSubmission(0, clientPointer), "zero buffer cached");
	Check(cache.NeedsSubmission(0, position), "previous VBO reused after zero buffer");
	Check(cache.NeedsSubmission(16, position), "out-of-range slot skipped");
	Check(cache.NeedsSubmission(16, position), "out-of-range slot cached");
	Check(!cache.NeedsSubmission(0, position), "out-of-range slot modified slot 0");
	return 0;
}

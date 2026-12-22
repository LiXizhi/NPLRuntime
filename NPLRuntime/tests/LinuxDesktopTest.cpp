#include "LinuxDesktop.h"
#include "Core/FramePacing.h"
#include "math/Arm64VertexMath.h"
#include <cmath>
#include <cstdio>
#include <sstream>

int main()
{
	// Two bottom-up rows with an ID byte and a partially transparent pixel.
	unsigned char hand[] = {1,0,2,0,0,0,0,0,0,0,0,0,1,0,2,0,32,8,42,
		10,20,30,128, 40,50,60,255};
	std::vector<unsigned char> cursor;
	int width = 0, height = 0;
	if (!ParaEngine::DecodeCursorTga(hand, sizeof(hand), cursor, width, height) ||
		width != 1 || height != 2 || cursor != std::vector<unsigned char>({60,50,40,255,30,20,10,128}))
		return 46;
	hand[17] |= 32;
	if (!ParaEngine::DecodeCursorTga(hand, sizeof(hand), cursor, width, height) ||
		cursor[0] != 30 || cursor[3] != 128 ||
		ParaEngine::DecodeCursorTga(hand, sizeof(hand)-1, cursor, width, height))
		return 47;
	hand[13] = 255;
	if (ParaEngine::DecodeCursorTga(hand, sizeof(hand), cursor, width, height)) return 48;
#ifdef PARA_LINUX_ARM64_VERTEX_MATH
	struct Vertex { unsigned char bones[4], weights[4]; };
	Vertex vertices[] = {{{31, 255, 0, 0}, {255, 0, 0, 0}}, {{57, 3, 8, 12}, {100, 80, 40, 35}}};
	using ParaEngine::Arm64VertexMath::FitsSkinPalette;
	if (!FitsSkinPalette(vertices, 2, 58) || FitsSkinPalette(vertices, 2, 0)) return 43;
	for (int k = 0; k < 4; ++k)
	{
		const auto saved = vertices[1].bones[k];
		vertices[1].bones[k] = 58;
		if (FitsSkinPalette(vertices, 2, 58)) return 44;
		vertices[1].bones[k] = saved;
	}
	vertices[0].weights[0] = 0;
	vertices[0].bones[0] = 149;
	if (FitsSkinPalette(vertices, 2, 58)) return 45;
	// Affine points include translation, normals do not. Projective quads
	// still need the perspective divide even when written in-place.
	const float matrix[4][4] = {{1, 2, -3, 0}, {2, -1, 3, 0}, {3, 0, 1, 1}, {2, -1, 8, 1}};
	for (int i = -10; i <= 10; ++i)
	{
		float x = i * 0.375f, y = 0.25f - x, z = 1 + i * i;
		float point[4], normal[4], projected[4];
		vst1q_f32(point, ParaEngine::Arm64VertexMath::Point(matrix, x, y, z));
		vst1q_f32(normal, ParaEngine::Arm64VertexMath::Direction(matrix, x, y, z));
		vst1q_f32(projected, ParaEngine::Arm64VertexMath::Project(matrix, x, y, z));
		for (int k = 0; k < 3; ++k)
		{
			float n = matrix[0][k] * x + matrix[1][k] * y + matrix[2][k] * z;
			if (normal[k] != n || point[k] != n + matrix[3][k] ||
				!(std::fabs(projected[k] - point[k] / (z + 1)) < 1e-5f)) return 41;
		}
	}
	for (int i = 0; i < 16; ++i)
	{
		float depth[4][6] = {};
		for (auto& row : depth) row[4] = 1;
		depth[i / 4][i % 4] = 0.75f;
		if (ParaEngine::Arm64VertexMath::TileMax(&depth[0][0], 6) != 0.75f) return 42;
	}
#endif
	const struct { const char* release; const char* id; } cases[] = {
		{"NAME=Kylin\nID=kylin\nID_LIKE=debian\n", "kylin"},
		{"ID_LIKE=kylin\nID=\"openkylin\"\r\n", "openkylin"},
		{"ID='ubuntu'\n", "ubuntu"},
		{"VERSION_ID=10\nID_LIKE=debian\n", ""},
		{"ID=\n", ""},
		{"", ""},
	};
	for (const auto& test : cases)
	{
		std::istringstream input(test.release);
		if (ParaEngine::ReadDistributionID(input) != test.id)
		{
			std::fprintf(stderr, "Incorrect distribution ID for %s\n", test.release);
			return 1;
		}
	}

	const double foreground = 1.0 / 30.0;
	const double background = ParaEngine::LinuxFrameInterval(foreground, false, false);
	const double minimized = ParaEngine::LinuxFrameInterval(foreground, true, true);
	if (ParaEngine::LinuxFrameInterval(foreground, true, false) != foreground ||
		background != 1.0 / 15.0 || minimized != 1.0 / 5.0 ||
		ParaEngine::LinuxFrameInterval(0.5, false, true) != 0.5 ||
		ParaEngine::GetRemainingFrameDelayMs(background, 0.012) != 54 ||
		ParaEngine::GetRemainingFrameDelayMs(minimized, 0.012, true) != 0)
	{
		std::fprintf(stderr, "Incorrect Linux frame pacing\n");
		return 1;
	}
	ParaEngine::LinuxFramePacer pacer;
	double start = 0;
	for (int i = 0; i < 300; ++i)
	{
		const double end = start + 14;
		start = end + pacer.DelayMs(start, end, 1000.0 / 30) + 0.8;
	}
	if (start < 9999 || start > 10001 || pacer.DelayMs(11000, 11014, 1000.0 / 30) != 19 ||
		pacer.DelayMs(11034, 11050, 200) != 184 || pacer.DelayMs(11234, 11280, 33) != 0 ||
		pacer.DelayMs(11280, 11322, 33, false, false) != 1 ||
		pacer.DelayMs(11322, 11330, 33, true) != 0 || pacer.DelayMs(11330, 11340, 0) != 1)
	{
		std::fprintf(stderr, "Incorrect Linux deadline handling\n");
		return 1;
	}
	ParaEngine::LinuxSwapPacer presentation;
	double lastSwap = 100;
	presentation.Begin(1000.0 / 30, true, false);
	if (presentation.BeforeSwap(lastSwap) != 0 || !presentation.Swapped()) return 1;
	for (int i = 0; i < 120; ++i)
	{
		presentation.Begin(1000.0 / 30, true, false);
		const double ready = lastSwap + (i % 2 ? 31 : 12);
		const double swap = ready + presentation.BeforeSwap(ready);
		if (swap - lastSwap < 33.32 || swap - lastSwap > 33.34) return 1;
		lastSwap = swap;
	}
	presentation.Begin(33.33, true, false);
	if (presentation.BeforeSwap(5000) || presentation.BeforeSwap(5001)) return 1;
	presentation.ObserveSleep(15);
	if (presentation.YieldBudgetMs() != 0) return 49;
	presentation.ObserveSleep(12);
	if (presentation.YieldBudgetMs() != 8) return 50;
	for (int i = 0; i < 64; ++i) presentation.SkippedSleep();
	if (presentation.YieldBudgetMs() != 0) return 51;
	presentation.ObserveSleep(12);
	for (int i = 0; i < 16; ++i) presentation.ObserveSleep(0.2);
	if (presentation.YieldBudgetMs() != 0) return 52;
	presentation.ObserveSleep(8);
	presentation.ObserveSleep(8);
	presentation.Begin(33.33, false, false);
	if (presentation.Enabled() || presentation.BeforeSwap(5002) || presentation.YieldBudgetMs()) return 1;
	presentation.Begin(33.33, true, true);
	if (presentation.Enabled()) return 1;
	presentation.Begin(16.67, true, false);
	if (presentation.Enabled()) return 1;
	ParaEngine::LinuxFrameStats stats;
	ParaEngine::LinuxFrameStats::Report report;
	stats.Record(0, 0, 0, report);
	stats.Record(100, 0, 0, report);
	stats.Reset(); // Drop a partial window on focus loss.
	double now = 10000;
	if (stats.Record(now, 0, 0, report))
		return 1;
	for (int window = 0; window < 2; ++window)
	{
		for (int i = 0; i < 120; ++i)
		{
			// The first window contains seven slow frames. The second is steady.
			now += window == 0 && i < 7 ? 80 : 20;
			if (stats.Record(now, i, 1000, report) != (i == 119))
				return 1;
		}
		if (report.medianMs != 20 || report.p95Ms != (window == 0 ? 80 : 20) ||
			report.over40Ms != (window == 0 ? 7 : 0) ||
			report.draws != 59.5 || report.triangles != 1000 || (window == 1 && report.fps != 50))
		{
			std::fprintf(stderr, "Incorrect Linux frame statistics\n");
			return 1;
		}
	}
	return 0;
}

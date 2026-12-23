#pragma once
#include "Common.h"
#include <chrono>
#include <vector>

class FCommandContext;

class FrameProfiler
{
public:
	enum Point : UINT { Start, Prepared, TreeStart, TreeEnd, Points };
	static constexpr UINT Warmup = 90, Measured = 240, BlockFrames = Warmup + Measured + 1;
	static constexpr UINT BenchmarkFrames = 6 * 2 * 3 * BlockFrames;

	void Initialize(bool benchmark);
	void BeginFrame(UINT frame, int scene, int mode, UINT candidates, bool cull, bool vsync, bool freeze, bool show, UINT distance);
	void Stamp(FCommandContext& ctx, Point point);
	void EndPreparation(FCommandContext& ctx);
	void Resolve(FCommandContext& ctx);
	void Submitted(UINT64 fence);
	void Panel(bool& vsync);
	bool Report();

private:
	using Clock = std::chrono::steady_clock;
	struct Timing
	{
		float frameMs = 0, cpuPrep = 0, gpuPrep = 0, gpuTree = 0, gpuScene = 0;
		UINT candidates = 0, path = 0, distance = 0;
		bool ready = false;
	};
	struct Slot
	{
		UINT64 fence = 0;
		UINT frame = 0;
	};
	static constexpr UINT Slots = 16;
	Slot slots[Slots];
	Slot* current = nullptr;
	ComPtr<ID3D12QueryHeap> queries;
	ComPtr<ID3D12Resource> readback;
	double tickMs = 0;
	Clock::time_point start, cpuStart;
	std::vector<Timing> records;
	UINT number = 0, first = 1;
	UINT64 config = 0;
	void Collect();
	Timing& At(UINT frame) { return records[(frame - 1) % records.size()]; }
};

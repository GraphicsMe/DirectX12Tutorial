#pragma once
#include "Common.h"
#include "Game.h"
#include "GpuBuffer.h"
#include "FrameProfiler.h"
#include "RootSignature.h"
#include "PipelineState.h"
#include <DirectXMath.h>
#include <vector>
#include <array>

class FCommandContext;
using DirectX::XMFLOAT3;
using DirectX::XMFLOAT4;
using DirectX::XMFLOAT4X4;

struct InstanceData
{
	XMFLOAT4 PositionScale, Bounds, Tint;
};
struct CullData
{
	XMFLOAT4 Planes[6];
	XMFLOAT4 EyeNear, ForwardScale;
	UINT CandidateCount, EnableCulling, ForcedLOD;
	float HighPx, MediumPx, Padding[3];
};
struct ViewData
{
	XMFLOAT4X4 ViewProjection, ClipToWorld;
	XMFLOAT4 Eye;
	UINT Markers[3], Frame;
	UINT ColorByLOD, Padding[3];
};
static_assert(sizeof(InstanceData) == 48 && sizeof(CullData) == 160 && sizeof(ViewData) == 176);
using DrawArgs = D3D12_DRAW_INDEXED_ARGUMENTS;
static_assert(sizeof(DrawArgs) == 20 && offsetof(DrawArgs, InstanceCount) == 4);

struct Command
{
	UINT batchOffset, lod;
	DrawArgs draw;
};
static_assert(sizeof(Command) == 28 && offsetof(Command, draw) == 8);
using Commands = std::array<Command, 3>;

class LODBatching : public FGame
{
public:
	LODBatching(const GameDesc& desc, int argc, char** argv);
	void OnStartup() override;
	void OnUpdate() override;
	void OnRender() override;
	void OnShutdown() override;
	bool Passed() const { return !failed; }

private:
	enum Layout { Fixed, Compact };
	enum Scene { CameraA, CameraB, All, None, Forest };
	static constexpr UINT Capacity = 1'000'000; // The 1M preset counts trees in decimal.
	static_assert((Capacity + 63) / 64 <= D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION);
	static constexpr int DefaultDistance = 256, BenchmarkDistance = 85;
	static constexpr int MinDistance = 32, MaxDistance = 2048;
	static constexpr float TreeSpacing = 3.2f;
	void BuildTrees();
	void BuildPipelines();
	void ResetView();
	void Overview();
	void FreezeOverview();
	void UpdateCamera();
	void ShowFrustum();
	void SelectTest();
	void SmallPanel();
	void FullPanel();
	void Validate(const void* data);
	void PrepareInstances(FCommandContext& ctx);
	void DrawScene(FCommandContext& ctx);
	void ReadStats();
	void SelectBenchmark();
	FrameProfiler profiler;
	bool benchmark = false, vsync = true;

	FGpuBuffer vertices, indices, smallScene, forest, visibleIDs, indirectArgs;
	FGpuBuffer tickets, trace;
	FRootSignature graphicsRoot, computeRoot, scatterRoot;
	FGraphicsPipelineState treePSO, skyPSO;
	FComputePipelineState fixedPSO, countPSO, prefixPSO, scatterPSO;
	ComPtr<ID3D12CommandSignature> signature;
	std::vector<InstanceData> trees, woods;
	const std::vector<InstanceData>& Data() const { return scene == Forest ? woods : trees; }
	FGpuBuffer& Instances() { return scene == Forest ? forest : smallScene; }

	// Read back completed frames only. Skip a sample if all slots are busy.
	struct Sample
	{
		ComPtr<ID3D12Resource> buffer;
		UINT64 fence = 0;
		UINT frame, count;
		int layout;
	};
	Sample samples[3];
	Sample* pending = nullptr;
	static constexpr UINT TestFrames = 38;
	static_assert(Capacity < (1u << 20) && TestFrames < 256);
	UINT frame = 0, lastFrame = 0, lastTotal = 0, checked = 0;
	Commands initial{}, last{};
	int scene = CameraA, layout = Fixed, lastLayout = Fixed;
	bool colors = false, fullPanel = false;
	UINT lastIDs[24] = {};
	int forced = 3;
	float highPx = 344, mediumPx = 238;
	int forestCount = 65536;
	int forestDistance = DefaultDistance;
	float overviewFar = 0;
	bool freeze = false, show = false, enabled = true, clean = false;
	bool test = false, failed = false, finished = false;
	XMFLOAT3 eye;
	float yaw, pitch, farZ;
	ViewData view{};
	XMFLOAT4X4 frozenInverse{};
	CullData cull{};
};

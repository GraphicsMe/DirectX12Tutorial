#pragma once
#include "Common.h"
#include "Game.h"
#include "GpuBuffer.h"
#include "FrameProfiler.h"
#include "RootSignature.h"
#include "PipelineState.h"
#include <DirectXMath.h>
#include <vector>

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
	UINT CandidateCount, EnableCulling, Padding[2];
};
struct ViewData
{
	XMFLOAT4X4 ViewProjection, ClipToWorld;
	XMFLOAT4 Eye;
};
static_assert(sizeof(InstanceData) == 48 && sizeof(CullData) == 112 && sizeof(ViewData) == 144);
using DrawArgs = D3D12_DRAW_INDEXED_ARGUMENTS;
static_assert(sizeof(DrawArgs) == 20 && offsetof(DrawArgs, InstanceCount) == 4);

class GPUCulling : public FGame
{
public:
	GPUCulling(const GameDesc& desc, int argc, char** argv);
	void OnStartup() override;
	void OnUpdate() override;
	void OnRender() override;
	void OnShutdown() override;
	bool Passed() const { return !failed; }

private:
	enum Mode { Direct, Indirect, GPU };
	enum Scene { Eight, All, None, Forest };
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
	void CpuCull(std::vector<UINT>& ids) const;
	std::vector<UINT> cpuIDs;
	void PrepareInstances(FCommandContext& ctx);
	void DrawScene(FCommandContext& ctx);
	void ReadStats();
	void SelectBenchmark();
	FrameProfiler profiler;
	bool benchmark = false, vsync = true;

	FGpuBuffer vertices, indices, smallScene, forest, visibleIDs, indirectArgs;
	FGpuBuffer trace;
	FRootSignature graphicsRoot, computeRoot;
	FGraphicsPipelineState treePSO, skyPSO;
	FComputePipelineState cullPSO;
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
		int mode, scene;
		bool enabled;
		std::vector<UINT> expected;
	};
	Sample samples[3];
	Sample* pending = nullptr;
	UINT frame = 0, lastFrame = 0, lastCount = 0, lastTotal = 0, checked = 0;
	int scene = Eight, mode = GPU, forestCount = 65536;
	int forestDistance = DefaultDistance;
	float overviewFar = 0;
	bool freeze = false, show = false, enabled = true, clean = false;
	bool test = false, failed = false, finished = false;
	XMFLOAT3 eye;
	float yaw, pitch, farZ;
	ViewData view{};
	XMFLOAT4X4 frozenInverse{};
	CullData cull{};
	DrawArgs args{};
};

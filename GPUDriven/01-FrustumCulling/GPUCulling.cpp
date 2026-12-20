#include "GPUCulling.h"
#include "BufferManager.h"
#include "CommandContext.h"
#include "CommandListManager.h"
#include "D3D12RHI.h"
#include "ImguiManager.h"
#include "RenderWindow.h"
#include <algorithm>
#include <cstdio>

extern FCommandListManager g_CommandListManager;
using namespace DirectX;
using BufferManager::g_SceneDepthZ;

void GPUCulling::BuildPipelines()
{
	auto& rhi = D3D12RHI::Get();
	computeRoot.Reset(3, 0);
	computeRoot[0].InitAsBufferCBV(0);
	computeRoot[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 1);
	computeRoot[2].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 2);
	computeRoot.Finalize(L"Frustum culling");
	auto cs = rhi.CreateShader(L"01-FrustumCulling/Shaders/CullingCS.hlsl", "Cull", "cs_5_1");
	cullPSO.SetRootSignature(computeRoot);
	cullPSO.SetComputeShader(CD3DX12_SHADER_BYTECODE(cs.Get()));
	cullPSO.Finalize();

	graphicsRoot.Reset(test ? 3 : 2, 0);
	if (test) graphicsRoot[2].InitAsBufferUAV(0, D3D12_SHADER_VISIBILITY_VERTEX);
	graphicsRoot[0].InitAsBufferCBV(0);
	graphicsRoot[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 2, D3D12_SHADER_VISIBILITY_VERTEX);
	graphicsRoot.Finalize(L"Tree drawing", D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
	D3D12_INPUT_ELEMENT_DESC layout[] = {
		{ "POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0 },
		{ "COLOR",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0 }
	};
	for (auto* pso : { &treePSO, &skyPSO })
	{
		bool tree = pso == &treePSO;
		auto file = L"01-FrustumCulling/Shaders/Instancing.hlsl";
		auto vs = rhi.CreateShader(file, tree ? (test ? "TraceVS" : "TreeVS") : "SkyVS", "vs_5_1");
		auto ps = rhi.CreateShader(file, tree ? "TreePS" : "SkyPS", "ps_5_1");
		pso->SetRootSignature(graphicsRoot);
		pso->SetRasterizerState(FPipelineState::RasterizerTwoSided);
		pso->SetBlendState(FPipelineState::BlendDisable);
		pso->SetDepthStencilState(tree ? FPipelineState::DepthStateReadWrite : FPipelineState::DepthStateDisabled);
		if (tree) pso->SetInputLayout(2, layout);
		pso->SetPrimitiveTopologyType(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
		pso->SetRenderTargetFormats(1, &RenderWindow::Get().GetColorFormat(), g_SceneDepthZ.GetFormat());
		pso->SetVertexShader(CD3DX12_SHADER_BYTECODE(vs.Get()));
		pso->SetPixelShader(CD3DX12_SHADER_BYTECODE(ps.Get()));
		pso->Finalize();
	}

	D3D12_INDIRECT_ARGUMENT_DESC draw = {};
	draw.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
	D3D12_COMMAND_SIGNATURE_DESC desc = {};
	desc.ByteStride = sizeof(DrawArgs);
	desc.NumArgumentDescs = 1;
	desc.pArgumentDescs = &draw;
	ThrowIfFailed(rhi.GetD3D12Device()->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&signature)));
}

void GPUCulling::OnStartup()
{
	ImGui::GetIO().IniFilename = nullptr;
	BuildTrees();
	BuildPipelines();
	if (benchmark || (!clean && !test)) profiler.Initialize(benchmark);
	CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_READBACK);
	if (test) trace.Create(L"VS trace", Capacity, sizeof(XMFLOAT4), nullptr, FGpuBuffer::View::Structured, true);
	auto desc = CD3DX12_RESOURCE_DESC::Buffer(test ?
		2*sizeof(DrawArgs) + visibleIDs.GetBufferSize() + trace.GetBufferSize() : sizeof(DrawArgs));
	for (auto& sample : samples)
		ThrowIfFailed(D3D12RHI::Get().GetD3D12Device()->CreateCommittedResource(&heap,
			D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&sample.buffer)));
}

void GPUCulling::CpuCull(std::vector<UINT>& ids) const
{
	ids.clear();
	ids.reserve(cull.CandidateCount);
	for (UINT id = 0; id < cull.CandidateCount; ++id)
	{
		auto sphere = Data()[id].Bounds;
		bool visible = true;
		if (cull.EnableCulling)
			for (auto& p : cull.Planes)
				if (p.x*sphere.x + p.y*sphere.y + p.z*sphere.z + p.w < -sphere.w)
				{
					visible = false;
					break;
				}
		if (visible) ids.push_back(id);
	}
}

static void Upload(FCommandContext& ctx, FGpuBuffer& dest, const void* data, UINT size)
{
	if (!size) return;
	auto src = ctx.ReserveUploadMemory(size);
	memcpy(src.CPU, data, size);
	ctx.TransitionResource(dest, D3D12_RESOURCE_STATE_COPY_DEST, true);
	ctx.GetCommandList()->CopyBufferRegion(dest.GetResource(), 0, src.D3d12Resource, src.Offset, size);
}

void GPUCulling::PrepareInstances(FCommandContext& ctx)
{
	args = { indices.GetElementCount(), 0, 0, 0, 0 };
	if (mode != GPU)
	{
		CpuCull(cpuIDs);
		args.InstanceCount = UINT(cpuIDs.size());
		Upload(ctx, visibleIDs, cpuIDs.data(), args.InstanceCount * sizeof(UINT));
	}

	if (mode != Direct)
		Upload(ctx, indirectArgs, &args, sizeof(args));

	if (mode == GPU)
	{
		if (test && pending) // Record the actual reset bytes before dispatch.
		{
			ctx.TransitionResource(indirectArgs, D3D12_RESOURCE_STATE_COPY_SOURCE, true);
			ctx.GetCommandList()->CopyBufferRegion(pending->buffer.Get(), sizeof(args),
				indirectArgs.GetResource(), 0, sizeof(args));
		}
		auto& cs = ctx.GetComputeContext();
		cs.TransitionResource(visibleIDs, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		cs.TransitionResource(indirectArgs, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		cs.SetRootSignature(computeRoot);
		cs.SetPipelineState(cullPSO);
		cs.SetDynamicConstantBufferView(0, sizeof(cull), &cull);
		cs.SetDynamicDescriptor(1, 0, Instances().GetSRV());
		D3D12_CPU_DESCRIPTOR_HANDLE outputs[] = { visibleIDs.GetUAV(), indirectArgs.GetUAV() };
		cs.SetDynamicDescriptors(2, 0, 2, outputs);
		cs.Dispatch((cull.CandidateCount + 63) / 64, 1, 1);
	}

	ctx.TransitionResource(visibleIDs, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	if (mode != Direct)
		ctx.TransitionResource(indirectArgs, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
}

void GPUCulling::DrawScene(FCommandContext& ctx)
{
	auto& back = RenderWindow::Get().GetBackBuffer();
	ctx.TransitionResource(back, D3D12_RESOURCE_STATE_RENDER_TARGET);
	ctx.TransitionResource(g_SceneDepthZ, D3D12_RESOURCE_STATE_DEPTH_WRITE, true);
	ctx.SetRenderTargets(1, &back.GetRTV(), g_SceneDepthZ.GetDSV());
	ctx.ClearDepth(g_SceneDepthZ);
	ctx.SetViewportAndScissor(0, 0, GetWidth(), GetHeight());
	ctx.SetRootSignature(graphicsRoot);
	ctx.SetDynamicConstantBufferView(0, sizeof(view), &view);
	ctx.SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	ctx.SetPipelineState(skyPSO);
	ctx.Draw(3);

	profiler.Stamp(ctx, FrameProfiler::TreeStart);
	ctx.SetPipelineState(treePSO);
	ctx.SetVertexBuffer(0, vertices.VertexBufferView());
	ctx.SetIndexBuffer(indices.IndexBufferView());
	D3D12_CPU_DESCRIPTOR_HANDLE inputs[] = { Instances().GetSRV(), visibleIDs.GetSRV() };
	ctx.SetDynamicDescriptors(1, 0, 2, inputs);
	if (test)
	{
		ctx.TransitionResource(trace, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		ctx.GetCommandList()->SetGraphicsRootUnorderedAccessView(2, trace.GetGpuAddress());
	}
	if (mode == Direct)
		ctx.DrawIndexedInstanced(args.IndexCountPerInstance, args.InstanceCount, 0, 0, 0);
	else
		ctx.ExecuteIndirect(signature.Get(), 1, indirectArgs.GetResource(), 0, nullptr, 0);
}

void GPUCulling::OnRender()
{
	if (finished) return;
	pending = nullptr;
	if (mode == Direct)
		lastFrame = frame; // CPU result available immediately after PrepareInstances.
	else if (test)
		pending = &samples[(frame-1)%3];
	else if (!clean)
		for (auto& s : samples)
			if (!s.fence) { pending = &s; break; }

	auto& ctx = FCommandContext::Begin(D3D12_COMMAND_LIST_TYPE_DIRECT, L"GPU Driven 01");
	profiler.Stamp(ctx, FrameProfiler::Start);
	PrepareInstances(ctx);
	profiler.EndPreparation(ctx);
	DrawScene(ctx);
	profiler.Resolve(ctx);

	if (pending)
	{
		pending->frame = frame;
		pending->mode = mode;
		pending->scene = scene;
		pending->count = cull.CandidateCount;
		pending->enabled = enabled;
		ctx.TransitionResource(indirectArgs, D3D12_RESOURCE_STATE_COPY_SOURCE, true);
		ctx.GetCommandList()->CopyBufferRegion(pending->buffer.Get(), 0, indirectArgs.GetResource(), 0, sizeof(args));
		if (test)
		{
			ctx.TransitionResource(visibleIDs, D3D12_RESOURCE_STATE_COPY_SOURCE, true);
			ctx.GetCommandList()->CopyBufferRegion(pending->buffer.Get(), 2*sizeof(args),
				visibleIDs.GetResource(), 0, cull.CandidateCount*sizeof(UINT));
			ctx.TransitionResource(trace, D3D12_RESOURCE_STATE_COPY_SOURCE, true);
			ctx.GetCommandList()->CopyBufferRegion(pending->buffer.Get(), 2*sizeof(args) + visibleIDs.GetBufferSize(),
				trace.GetResource(), 0, cull.CandidateCount*sizeof(XMFLOAT4));
			CpuCull(pending->expected);
		}
	}
	else if (mode == Direct)
	{
		lastTotal = cull.CandidateCount;
		lastCount = args.InstanceCount;
	}
	else if (test) failed = true;

	ImguiManager::Get().Render(ctx, RenderWindow::Get());
	ctx.TransitionResource(RenderWindow::Get().GetBackBuffer(), D3D12_RESOURCE_STATE_PRESENT);
	UINT64 fence = ctx.Finish(false);
	if (pending) pending->fence = fence;
	profiler.Submitted(fence);
	RenderWindow::Get().Present(vsync);
	if (benchmark && frame == FrameProfiler::BenchmarkFrames)
	{
		finished = true;
		PostQuitMessage(0);
	}
	if (test && frame == 60)
	{
		g_CommandListManager.WaitForFence(fence);
		ReadStats();
		finished = true;
		PostQuitMessage(0);
	}
}

void GPUCulling::SelectTest()
{
	// Repeat with the same allocations, including nonzero -> zero and a partial group.
	int step = (frame-1) % 10;
	int round = (frame-1) / 10;
	mode = step == 0 || (round == 3 && step == 8) ? Indirect : GPU;
	scene = step < 3 ? Eight : step == 3 ? None : step == 4 ? All : Forest;
	enabled = step != 1 && step != 8;
	forestCount = step == 5 ? 65 : step == 6 ? 16384 : round < 2 ? 65536 : int(Capacity);
	forestDistance = round == 0 ? BenchmarkDistance : round == 4 ? MinDistance :
		round == 5 ? MaxDistance : DefaultDistance;
	ResetView();
	if (step == 9)
	{
		bool fullScene = round == 1 || round == 2;
		if (fullScene) Overview();
		else FreezeOverview();
		auto before = cull;
		UpdateCamera();
		failed |= freeze == fullScene || show == fullScene;
		if (!fullScene) failed |= memcmp(before.Planes, cull.Planes, sizeof(cull.Planes)) != 0;
		else
		{
			CpuCull(cpuIDs);
			failed |= cpuIDs.size() != cull.CandidateCount;
		}
	}
	// Only the test harness requires a sample from every frame.
	auto& old = samples[(frame-1)%3];
	if (old.fence) { g_CommandListManager.WaitForFence(old.fence); ReadStats(); }
}

void GPUCulling::ReadStats()
{
	for (auto& s : samples)
	{
		if (!s.fence || !g_CommandListManager.IsFenceComplete(s.fence)) continue;
		D3D12_RANGE range{0, test ? 2*sizeof(DrawArgs) + visibleIDs.GetBufferSize() + s.count*sizeof(XMFLOAT4) : sizeof(DrawArgs)};
		void* data = nullptr;
		ThrowIfFailed(s.buffer->Map(0, &range, &data));
		auto result = static_cast<const DrawArgs*>(data);
		UINT count = result->InstanceCount;
		if (s.frame > lastFrame)
		{
			lastFrame = s.frame;
			lastCount = count;
			lastTotal = s.count;
		}
		if (test)
		{
			DrawArgs reset{ indices.GetElementCount(), 0, 0, 0, 0 };
			bool ok = s.mode != GPU || memcmp(&result[1], &reset, sizeof(reset)) == 0;
			DrawArgs expected = reset;
			expected.InstanceCount = UINT(s.expected.size());
			ok &= memcmp(result, &expected, sizeof(expected)) == 0;
			auto ids = reinterpret_cast<const UINT*>(result+2);
			std::vector<UINT> actual(ids, ids + std::min(count,s.count));
			printf("frame=%u mode=%s scene=%d cull=%d total=%u reset=%d args=[%u,%u,%u,%d,%u] ids=",
				s.frame, s.mode == GPU ? "GPU" : "CPU", s.scene, s.enabled, s.count,
				s.mode == GPU ? int(result[1].InstanceCount) : -1, result->IndexCountPerInstance,
				count, result->StartIndexLocation, result->BaseVertexLocation, result->StartInstanceLocation);
			if (s.scene != Forest) for (UINT id : actual) printf(" %u", id);
			auto vs = reinterpret_cast<const XMFLOAT4*>(ids + Capacity);
			auto& source = s.scene == Forest ? woods : trees;
			for (UINT slot = 0; slot < actual.size(); ++slot)
			{
				UINT id = actual[slot];
				ok &= id < s.count && vs[slot].w == float(id)
					&& memcmp(&vs[slot], &source[id].PositionScale, 3*sizeof(float)) == 0;
				if (s.scene == Eight && s.enabled)
					printf(" vs[%u]=%.0f@(%.1f,%.1f,%.1f)", slot, vs[slot].w, vs[slot].x, vs[slot].y, vs[slot].z);
			}
			std::sort(actual.begin(), actual.end());
			ok &= actual == s.expected;
			if (s.scene == Eight && s.enabled) ok &= actual == std::vector<UINT>{1,4,6};
			if (s.scene == None) ok &= count == 0;
			if (s.scene == All || !s.enabled) ok &= count == s.count;
			printf(" %s\n", ok ? "PASS" : "FAIL");
			failed |= !ok;
			++checked;
		}
		D3D12_RANGE written{0,0};
		s.buffer->Unmap(0, &written);
		s.fence = 0;
	}
}

void GPUCulling::OnShutdown()
{
	g_CommandListManager.GetGraphicsQueue().Flush();
	if (benchmark) failed = !finished || !profiler.Report();
	ReadStats();
	if (test)
	{
		failed |= checked != frame || frame < 60;
		printf("checked=%u %s\n", checked, failed ? "FAIL" : "PASS");
	}
}

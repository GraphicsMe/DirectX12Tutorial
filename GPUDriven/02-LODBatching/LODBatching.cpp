#include "LODBatching.h"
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

void LODBatching::BuildPipelines()
{
	auto& rhi = D3D12RHI::Get();
	computeRoot.Reset(3, 0);
	computeRoot[0].InitAsBufferCBV(0);
	computeRoot[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 1);
	computeRoot[2].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 2);
	computeRoot.Finalize(L"Frustum culling");
	scatterRoot.Reset(3, 0);
	scatterRoot[0].InitAsConstants(0, 1);
	scatterRoot[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 2);
	scatterRoot[2].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 1);
	scatterRoot.Finalize(L"Scatter by LOD");
	auto build = [&](FComputePipelineState& pso, const char* entry, bool scatter = false)
	{
		auto file = scatter ? L"02-LODBatching/Shaders/Scatter.hlsl" : L"02-LODBatching/Shaders/CullingCS.hlsl";
		auto shader = rhi.CreateShader(file, entry, "cs_5_1");
		pso.SetRootSignature(scatter ? scatterRoot : computeRoot);
		pso.SetComputeShader(CD3DX12_SHADER_BYTECODE(shader.Get()));
		pso.Finalize();
	};
	build(fixedPSO, "Fixed");
	build(countPSO, "Count");
	build(prefixPSO, "Prefix");
	build(scatterPSO, "Scatter", true);

	graphicsRoot.Reset(test ? 4 : 3, 0);
	graphicsRoot[2].InitAsConstants(1, 2, D3D12_SHADER_VISIBILITY_VERTEX);
	if (test) graphicsRoot[3].InitAsBufferUAV(0, D3D12_SHADER_VISIBILITY_VERTEX);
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
		auto file = L"02-LODBatching/Shaders/Instancing.hlsl";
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

	D3D12_INDIRECT_ARGUMENT_DESC args[2] = {};
	args[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
	args[0].Constant.RootParameterIndex = 2; // b1: batchOffset and LOD
	args[0].Constant.Num32BitValuesToSet = 2;
	args[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
	D3D12_COMMAND_SIGNATURE_DESC desc = { sizeof(Command), 2, args, 0 };
	ThrowIfFailed(rhi.GetD3D12Device()->CreateCommandSignature(&desc,
		graphicsRoot.GetSignature(), IID_PPV_ARGS(&signature)));
}

void LODBatching::OnStartup()
{
	ImGui::GetIO().IniFilename = nullptr;
	BuildTrees();
	BuildPipelines();
	if (benchmark || (!clean && !test)) profiler.Initialize(benchmark);
	if (clean && !test) return;
	CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_READBACK);
	if (test) trace.Create(L"VS trace", 3 * Capacity, 16, nullptr, FGpuBuffer::View::Structured, true);
	auto desc = CD3DX12_RESOURCE_DESC::Buffer(test ?
		2 * sizeof(Commands) + visibleIDs.GetBufferSize() + trace.GetBufferSize() : sizeof(Commands) + sizeof(lastIDs));
	for (auto& sample : samples)
	{
		ThrowIfFailed(D3D12RHI::Get().GetD3D12Device()->CreateCommittedResource(&heap,
			D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&sample.buffer)));
		if (test) break; // test waits for each frame, so one readback is enough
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

void LODBatching::PrepareInstances(FCommandContext& ctx)
{
	const UINT n = cull.CandidateCount;
	for (auto& cmd : initial)
		cmd.batchOffset = layout == Fixed ? cmd.lod * n : 0;
	Upload(ctx, indirectArgs, initial.data(), sizeof(Commands));
	if (test)
	{
		ctx.TransitionResource(indirectArgs, D3D12_RESOURCE_STATE_COPY_SOURCE, true);
		ctx.GetCommandList()->CopyBufferRegion(pending->buffer.Get(), sizeof(Commands),
			indirectArgs.GetResource(), 0, sizeof(Commands));
	}

	auto& cs = ctx.GetComputeContext();
	auto& output = layout == Fixed ? visibleIDs : tickets;
	cs.TransitionResource(output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	cs.TransitionResource(indirectArgs, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	cs.SetRootSignature(computeRoot);
	cs.SetPipelineState(layout == Fixed ? fixedPSO : countPSO);
	cs.SetDynamicConstantBufferView(0, sizeof(cull), &cull);
	cs.SetDynamicDescriptor(1, 0, Instances().GetSRV());
	D3D12_CPU_DESCRIPTOR_HANDLE outputs[] = { indirectArgs.GetUAV(), output.GetUAV() };
	cs.SetDynamicDescriptors(2, 0, 2, outputs);
	cs.Dispatch((n + 63) / 64, 1, 1);

	if (layout == Compact)
	{
		// The command buffer stays in UAV state between Count and Prefix.
		cs.FlushResourceBarriers();
		auto barrier = CD3DX12_RESOURCE_BARRIER::UAV(indirectArgs.GetResource());
		cs.GetCommandList()->ResourceBarrier(1, &barrier);
		cs.SetPipelineState(prefixPSO);
		cs.Dispatch(1, 1, 1);

		cs.TransitionResource(indirectArgs, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		cs.TransitionResource(tickets, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		cs.TransitionResource(visibleIDs, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		cs.SetRootSignature(scatterRoot);
		cs.SetPipelineState(scatterPSO);
		cs.GetCommandList()->SetComputeRoot32BitConstant(0, n, 0);
		D3D12_CPU_DESCRIPTOR_HANDLE inputs[] = { indirectArgs.GetSRV(), tickets.GetSRV() };
		cs.SetDynamicDescriptors(1, 0, 2, inputs);
		cs.SetDynamicDescriptor(2, 0, visibleIDs.GetUAV());
		cs.Dispatch((n + 63) / 64, 1, 1);
	}
	ctx.TransitionResource(visibleIDs, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	ctx.TransitionResource(indirectArgs, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
}

void LODBatching::DrawScene(FCommandContext& ctx)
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
		ctx.GetCommandList()->SetGraphicsRootUnorderedAccessView(3, trace.GetGpuAddress());
	}
	ctx.ExecuteIndirect(signature.Get(), 3, indirectArgs.GetResource(), 0, nullptr, 0);
}

void LODBatching::OnRender()
{
	if (finished) return;
	pending = nullptr;
	if (test || !clean)
		for (auto& s : samples)
			if (!s.fence) { pending = &s; break; }

	auto& ctx = FCommandContext::Begin(D3D12_COMMAND_LIST_TYPE_DIRECT, L"GPU Driven 02");
	profiler.Stamp(ctx, FrameProfiler::Start);
	PrepareInstances(ctx);
	profiler.EndPreparation(ctx);
	DrawScene(ctx);
	profiler.Resolve(ctx);

	if (pending)
	{
		pending->frame = frame;
		pending->layout = layout;
		pending->count = cull.CandidateCount;
		ctx.TransitionResource(indirectArgs, D3D12_RESOURCE_STATE_COPY_SOURCE, true);
		ctx.GetCommandList()->CopyBufferRegion(pending->buffer.Get(), 0, indirectArgs.GetResource(), 0, sizeof(Commands));
		if (!test && pending->count == 8)
		{
			// Only the eight-tree panel needs the ID list.
			ctx.TransitionResource(visibleIDs, D3D12_RESOURCE_STATE_COPY_SOURCE, true);
			ctx.GetCommandList()->CopyBufferRegion(pending->buffer.Get(), sizeof(Commands),
				visibleIDs.GetResource(), 0, sizeof(lastIDs));
		}
		if (test)
		{
			UINT slots = cull.CandidateCount * (layout == Compact ? 1 : 3);
			UINT offset = 2 * sizeof(Commands);
			ctx.TransitionResource(visibleIDs, D3D12_RESOURCE_STATE_COPY_SOURCE, true);
			ctx.GetCommandList()->CopyBufferRegion(pending->buffer.Get(), offset,
				visibleIDs.GetResource(), 0, slots * sizeof(UINT));
			ctx.TransitionResource(trace, D3D12_RESOURCE_STATE_COPY_SOURCE, true);
			ctx.GetCommandList()->CopyBufferRegion(pending->buffer.Get(), offset + slots * sizeof(UINT),
				trace.GetResource(), 0, slots * 16);
		}
	}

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
	if (test)
	{
		g_CommandListManager.WaitForFence(fence);
		ReadStats();
		if (frame == TestFrames)
		{
			finished = true;
			PostQuitMessage(0);
		}
	}
}

void LODBatching::ReadStats()
{
	for (auto& s : samples)
	{
		if (!s.fence || !g_CommandListManager.IsFenceComplete(s.fence)) continue;
		UINT slots = s.count * (s.layout == Compact ? 1 : 3);
		size_t bytes = test ? 2 * sizeof(Commands) + slots * 20 : sizeof(Commands);
		if (!test && s.count == 8) bytes += sizeof(lastIDs);
		D3D12_RANGE range{ 0, bytes };
		void* data = nullptr;
		ThrowIfFailed(s.buffer->Map(0, &range, &data));
		if (s.frame > lastFrame)
		{
			lastFrame = s.frame;
			lastTotal = s.count;
			lastLayout = s.layout;
			memcpy(last.data(), data, sizeof(last));
			if (!test && s.count == 8)
				memcpy(lastIDs, static_cast<const Command*>(data) + 3, sizeof(lastIDs));
		}
		if (test) Validate(data);
		D3D12_RANGE written{0,0};
		s.buffer->Unmap(0, &written);
		s.fence = 0;
	}
}

void LODBatching::OnShutdown()
{
	g_CommandListManager.GetGraphicsQueue().Flush();
	if (benchmark) failed = !finished || !profiler.Report();
	ReadStats();
	if (test)
	{
		failed |= checked != frame || frame < TestFrames;
		printf("checked=%u %s\n", checked, failed ? "FAIL" : "PASS");
	}
}

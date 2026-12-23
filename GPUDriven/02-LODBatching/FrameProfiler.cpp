#include "FrameProfiler.h"
#include "CommandContext.h"
#include "CommandListManager.h"
#include "D3D12RHI.h"
#include "d3dx12.h"
#include "imgui.h"
#include <algorithm>
#include <cstdio>

extern FCommandListManager g_CommandListManager;

void FrameProfiler::Initialize(bool benchmark)
{
	records.resize(benchmark ? BenchmarkFrames : Measured + Slots);
	auto device = D3D12RHI::Get().GetD3D12Device();
	auto queue = g_CommandListManager.GetGraphicsQueue().GetD3D12CommandQueue();
	UINT64 hz = 0;
	ThrowIfFailed(queue->GetTimestampFrequency(&hz));
	tickMs = 1000.0 / double(hz);
	D3D12_QUERY_HEAP_DESC desc = {};
	desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
	desc.Count = Points * Slots;
	ThrowIfFailed(device->CreateQueryHeap(&desc, IID_PPV_ARGS(&queries)));
	CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_READBACK);
	auto buffer = CD3DX12_RESOURCE_DESC::Buffer(sizeof(UINT64) * desc.Count);
	ThrowIfFailed(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
		D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)));
}

void FrameProfiler::BeginFrame(UINT frame, int scene, int mode, UINT candidates,
	bool cull, bool vsync, bool freeze, bool show, UINT distance)
{
	if (!queries) return;
	auto now = Clock::now();
	if (number) At(number).frameMs = std::chrono::duration<float,std::milli>(now-start).count();
	start = now;
	Collect();
	UINT64 key = (UINT64(distance) << 48) | (UINT64(candidates) << 16) | (scene << 8) | (mode << 4)
		| (cull << 3) | (vsync << 2) | (freeze << 1) | UINT(show);
	if (key != config) first = frame;
	config = key;
	number = frame;
	auto& row = At(frame);
	row = {};
	row.candidates = candidates;
	row.path = mode;
	row.distance = distance;

	// Never wait for a busy query slot in the frame loop.
	auto& slot = slots[frame % Slots];
	current = slot.fence ? nullptr : &slot;
	if (current) current->frame = frame;
}

void FrameProfiler::Stamp(FCommandContext& ctx, Point point)
{
	if (!current) return;
	UINT index = (number % Slots) * Points + point;
	ctx.GetCommandList()->EndQuery(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, index);
	if (point == Start) cpuStart = Clock::now();
}

void FrameProfiler::EndPreparation(FCommandContext& ctx)
{
	if (!current) return;
	ctx.FlushResourceBarriers();
	At(number).cpuPrep = std::chrono::duration<float,std::milli>(Clock::now()-cpuStart).count();
	Stamp(ctx, Prepared);
}

void FrameProfiler::Resolve(FCommandContext& ctx)
{
	if (!current) return;
	Stamp(ctx, TreeEnd);
	UINT index = (number % Slots) * Points;
	ctx.GetCommandList()->ResolveQueryData(queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
		index, Points, readback.Get(), index * sizeof(UINT64));
}

void FrameProfiler::Submitted(UINT64 fence)
{
	if (current) current->fence = fence;
}

void FrameProfiler::Collect()
{
	for (auto& slot : slots)
	{
		if (!slot.fence || !g_CommandListManager.IsFenceComplete(slot.fence)) continue;
		// A very long stall may have retired the associated history entry.
		if (number - slot.frame < records.size())
		{
			UINT index = (slot.frame % Slots) * Points;
			D3D12_RANGE range{ index*sizeof(UINT64), (index+Points)*sizeof(UINT64) };
			void* mapped = nullptr;
			ThrowIfFailed(readback->Map(0, &range, &mapped));
			auto t = static_cast<const UINT64*>(mapped) + index;
			auto& row = At(slot.frame);
			if (t[Start] <= t[Prepared] && t[Prepared] <= t[TreeStart] && t[TreeStart] <= t[TreeEnd])
			{
				row.gpuPrep = float((t[Prepared]-t[Start])*tickMs);
				row.gpuTree = float((t[TreeEnd]-t[TreeStart])*tickMs);
				row.gpuScene = float((t[TreeEnd]-t[Start])*tickMs);
				row.ready = true;
			}
			D3D12_RANGE written{0,0};
			readback->Unmap(0, &written);
		}
		slot.fence = 0;
	}
}

void FrameProfiler::Panel(bool& vsync)
{
	ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x-18,18), ImGuiCond_Once, ImVec2(1,0));
	ImGui::SetNextWindowBgAlpha(.91f);
	if (ImGui::Begin("Frame timing", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		float history[Measured] = {};
		UINT frames = 0, samples = 0;
		Timing sum;
		for (UINT i = std::max(first,number > Measured ? number-Measured : 1u); i < number; ++i)
		{
			auto& row = At(i);
			history[frames++] = row.frameMs;
			sum.frameMs += row.frameMs;
			if (!row.ready) continue;
			++samples;
			sum.cpuPrep += row.cpuPrep;
			sum.gpuPrep += row.gpuPrep;
			sum.gpuTree += row.gpuTree;
			sum.gpuScene += row.gpuScene;
		}
		float ms = frames ? sum.frameMs / frames : 0;
		const ImVec4 mint(.36f,.92f,.76f,1);
		const ImVec4 blue(.47f,.76f,1.f,1);
		ImGui::TextColored(mint,"%6.1f FPS   %6.2f ms", ms > 0 ? 1000.f/ms : 0, ms);
		ImGui::SameLine();
		ImGui::Checkbox("VSync", &vsync);
		ImGui::PushStyleColor(ImGuiCol_PlotLines, mint);
		float peak = *std::max_element(history,history+Measured);
		char label[64];
		sprintf_s(label,"Frame ms    peak %.2f", peak);
		ImGui::PlotLines("##frame", history, frames, 0, label, 0, std::max(2.f,peak*1.2f), ImVec2(266,60));
		ImGui::PopStyleColor();
		if (frames)
		{
			UINT rank = (frames * 95 + 99) / 100 - 1;
			std::nth_element(history, history+rank, history+frames);
			ImGui::TextDisabled("Frame P95             %8.2f ms",history[rank]);
		}
		ImGui::Separator();
		float inv = samples ? 1.f/samples : 0.f;
		ImGui::Text("CPU  Prepare          %8.3f ms",sum.cpuPrep*inv);
		ImGui::TextColored(blue,"GPU  Scene            %8.3f ms",sum.gpuScene*inv);
		ImGui::Text("     Prepare          %8.3f ms",sum.gpuPrep*inv);
		ImGui::Text("     Tree draw        %8.3f ms",sum.gpuTree*inv);
		ImGui::TextDisabled("Mean: %u frames / %u GPU samples", frames,samples);
#ifdef _DEBUG
		ImGui::TextColored(ImVec4(1,.75f,.33f,1),"Debug + GPU validation");
#endif
	}
	ImGui::End();
}

bool FrameProfiler::Report()
{
	// Called only after shutdown has flushed the graphics queue. Skip each
	// block's final frame so all reported intervals have a following start.
	Collect();
	const char* names[] = {"lod0","fixed","compact"};
	printf("round,candidates,distance,path,sample,frame_ms,cpu_prep_ms,gpu_prep_ms,gpu_tree_ms,gpu_scene_ms\n");
	for (UINT block = 0; block < BenchmarkFrames / BlockFrames; ++block)
		for (UINT j = 0; j < Measured; ++j)
		{
			auto& t = At(block*BlockFrames + Warmup + 1 + j);
			if (!t.ready || t.frameMs <= 0)
			{
				fprintf(stderr, "Missing timing in block %u sample %u\n",block,j);
				return false;
			}
			printf("%u,%u,%u,%s,%u,%.6f,%.6f,%.6f,%.6f,%.6f\n",block/6+1,
				t.candidates,t.distance,names[t.path],j+1,t.frameMs,t.cpuPrep,t.gpuPrep,t.gpuTree,t.gpuScene);
		}
	return true;
}

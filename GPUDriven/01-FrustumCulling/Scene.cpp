#include "GPUCulling.h"
#include "ImguiManager.h"
#include <algorithm>
#include <cstdlib>
#include <random>
#include <string>

using namespace DirectX;

GPUCulling::GPUCulling(const GameDesc& desc, int argc, char** argv) : FGame(desc)
{
	bool overview = false, overviewOnly = false;
	for (int i = 1; i < argc; ++i)
	{
		std::string option(argv[i]);
		if (option == "--test") test = true;
		if (option == "--benchmark") benchmark = true;
		if (option == "--no-vsync") vsync = false;
		if (option == "--clean") clean = true;
		if (option == "--overview") overview = true;
		if (option == "--overview-only") overviewOnly = true;
		if (option.rfind("--trees=", 0) == 0)
			forestCount = std::clamp(std::atoi(argv[i]+8), 1, int(Capacity));
		if (option.rfind("--distance=", 0) == 0)
			forestDistance = std::clamp(std::atoi(argv[i]+11), MinDistance, MaxDistance);
		if (option == "--forest") scene = Forest;
		if (option == "--all") scene = All;
		if (option == "--none") scene = None;
		if (option == "--direct") mode = Direct;
		if (option == "--indirect") mode = Indirect;
		if (option == "--unculled") enabled = false;
	}
	if (benchmark && !test)
	{
		clean = true;
		vsync = overview = overviewOnly = false;
		scene = Forest;
		forestDistance = BenchmarkDistance;
	}
	else benchmark = false;
	ResetView();
	if (overview) FreezeOverview();
	else if (overviewOnly) Overview();
}

void GPUCulling::BuildTrees()
{
	struct Vertex { XMFLOAT3 position, color; };
	std::vector<Vertex> mesh;
	std::vector<UINT> triangles;
	// Faceted pine. Each ring shares vertices within a face only.
	auto ring = [&](float base, float top, float radius, float upper, XMFLOAT3 color)
	{
		for (int i = 0; i < 8; ++i)
		{
			float a = i * XM_PIDIV4, b = a + XM_PIDIV4;
			float light = .81f + .22f * cosf(a + 2.6f);
			XMFLOAT3 c{ color.x*light, color.y*light, color.z*light };
			UINT j = UINT(mesh.size());
			mesh.push_back({ { radius*cosf(a), base, radius*sinf(a) }, c });
			mesh.push_back({ { radius*cosf(b), base, radius*sinf(b) }, c });
			mesh.push_back({ { upper*cosf(a), top, upper*sinf(a) }, c });
			triangles.insert(triangles.end(), { j, j+1, j+2 });
			if (upper > 0)
			{
				mesh.push_back({ { upper*cosf(b), top, upper*sinf(b) }, c });
				triangles.insert(triangles.end(), { j+2, j+1, j+3 });
			}
		}
	};
	ring(0, 1.55f, .15f, .095f, { .54f,.31f,.16f });
	ring(.72f, 2.52f, 1.12f, 0, { .09f,.42f,.34f });
	ring(1.55f, 3.24f, .92f, 0, { .13f,.56f,.40f });
	ring(2.31f, 4, .70f, 0, { .32f,.69f,.42f });
	// A flat patch of shade at the foot of each tree, part of the same mesh.
	ring(.01f, .01f, .94f, 0, { .35f,.51f,.32f });
	vertices.Create(L"Pine vertices", UINT(mesh.size()), sizeof(Vertex), mesh.data());
	indices.Create(L"Pine indices", UINT(triangles.size()), sizeof(UINT), triangles.data());

	auto tree = [](float x, float z, float s, float tint)
	{
		return InstanceData{ {x,0,z,s}, {x,2*s,z,2.21f*s}, {tint,1,1.4f-.5f*tint,1} };
	};
	trees = { tree(-12,6,1,1), tree(-4,9,1,1.45f), tree(12,6,1,1), tree(-8,-2,1,1),
			  tree(0,12,1.24f,.72f), tree(7,-3,1,1), tree(4,8,.87f,1.16f), tree(-5,24,1,1) };
	std::mt19937 rng(42);
	std::uniform_real_distribution<float> random(0,1);
	// Prefixes of the sequence grow outwards in square rings.
	woods.reserve(Capacity);
	int x = 0, z = 0, dx = 0, dz = -1;
	for (UINT i = 0; i < Capacity; ++i)
	{
		float px = TreeSpacing*x + 1.8f*random(rng), pz = TreeSpacing*z + 1.8f*random(rng);
		float scale = .55f + .85f*random(rng);
		woods.push_back(tree(px, pz, scale, .65f+random(rng)));
		if (x == z || (x < 0 && x == -z) || (x > 0 && x == 1-z))
		{
			int old = dx;
			dx = -dz;
			dz = old;
		}
		x += dx;
		z += dz;
	}
	using View = FGpuBuffer::View;
	smallScene.Create(L"Instances (8)", 8, sizeof(InstanceData), trees.data(), View::Structured);
	forest.Create(L"Instances (forest)", Capacity, sizeof(InstanceData), woods.data(), View::Structured);
	visibleIDs.Create(L"VisibleInstanceIDs", Capacity, sizeof(UINT), nullptr, View::Structured, true);
	indirectArgs.Create(L"IndirectArgs", 1, sizeof(DrawArgs), nullptr, View::Raw, true);
}

void GPUCulling::ResetView()
{
	freeze = show = false;
	overviewFar = 0;
	eye = { 0, 3.1f, 0 };
	yaw = 0;
	pitch = -.13f;
	farZ = 18;
	if (scene == All) { eye = {0,12,-25}; pitch = -.30f; farZ = 65; }
	if (scene == None) { eye.z = 32; pitch = 0; }
	if (scene == Forest) { eye = {0,9,-26}; pitch = -.22f; }
}

void GPUCulling::FreezeOverview()
{
	UpdateCamera();
	freeze = show = true;
	Overview();
}

static XMVECTOR FrustumCorner(int i, FXMMATRIX inverse)
{
	auto clip = XMVectorSet(i&1 ? 1.f : -1.f, i&2 ? 1.f : -1.f, i&4 ? 1.f : 0.f, 1);
	return XMVector3TransformCoord(clip, inverse);
}

void GPUCulling::Overview()
{
	// Fit either the locked frustum or the whole scene, without changing the culling state.
	yaw = 0;
	pitch = freeze ? -.96f : -1.12f;
	auto forward = XMVectorSet(0, sinf(pitch), cosf(pitch), 0);
	auto up = XMVectorSet(0, cosf(pitch), -sinf(pitch), 0);
	float half = scene == Forest ? ceilf(sqrtf(float(forestCount)) / 2) * TreeSpacing + 4 : 16;
	auto inverse = XMLoadFloat4x4(&frozenInverse);
	XMVECTOR points[8];
	auto center = XMVectorZero();
	for (int i = 0; i < 8; ++i)
	{
		points[i] = freeze ? FrustumCorner(i, inverse) :
			XMVectorSet(i&1 ? half : -half, i&2 ? 6.f : 0.f, i&4 ? half : -half, 1);
		if (!freeze && scene != Forest) points[i] += XMVectorSet(0, 0, 10, 0);
		center += points[i] / 8;
	}
	float tanY = tanf(XM_PIDIV4 / 2), tanX = tanY * GetWidth() / GetHeight();
	// Leave room for the two corner panels around the wide end of a frozen frustum.
	float margin = freeze ? 1.46f : 1.12f;
	float distance = 0, depth = 0;
	for (auto point : points)
	{
		auto delta = point - center;
		float x = XMVectorGetX(delta), y = XMVectorGetX(XMVector3Dot(delta, up));
		float z = XMVectorGetX(XMVector3Dot(delta, forward));
		distance = std::max(distance, margin * std::max(fabsf(x)/tanX, fabsf(y)/tanY) - z);
		depth = std::max(depth, z);
	}
	XMStoreFloat3(&eye, center - forward * distance);
	overviewFar = distance + depth + 10;
}

void GPUCulling::UpdateCamera()
{
	XMVECTOR forward = XMVectorSet(sinf(yaw)*cosf(pitch), sinf(pitch), cosf(yaw)*cosf(pitch), 0);
	auto camera = XMMatrixLookToLH(XMLoadFloat3(&eye), forward, XMVectorSet(0,1,0,0));
	if (scene == Forest) farZ = float(forestDistance);
	float farPlane = overviewFar > 0 ? overviewFar : freeze ? std::max(600.f, farZ*3) : farZ;
	auto projection = XMMatrixPerspectiveFovLH(XM_PIDIV4, float(GetWidth())/GetHeight(), .25f, farPlane);
	auto vp = camera * projection;
	XMStoreFloat4x4(&view.ViewProjection, vp);
	XMStoreFloat4x4(&view.ClipToWorld, XMMatrixInverse(nullptr, vp));
	float fog = scene == Forest ? BenchmarkDistance / farZ : .56f;
	if (overviewFar > 0) fog = 22.f / overviewFar;
	else if (freeze) fog *= .10f;
	view.Eye = { eye.x, eye.y, eye.z, fog };
	if (!freeze)
	{
		frozenInverse = view.ClipToWorld;
		// Row vectors. D3D clip volume: -w <= x,y <= w, 0 <= z <= w.
		auto columns = XMMatrixTranspose(vp);
		auto w = columns.r[3];
		XMVECTOR planes[] = { w+columns.r[0], w-columns.r[0], w+columns.r[1],
			w-columns.r[1], columns.r[2], w-columns.r[2] };
		for (int i = 0; i < 6; ++i)
			XMStoreFloat4(&cull.Planes[i], XMPlaneNormalize(planes[i]));
	}
	cull.CandidateCount = scene == Forest ? UINT(forestCount) : 8;
	cull.EnableCulling = enabled;
}

void GPUCulling::ShowFrustum()
{
	auto inverse = XMLoadFloat4x4(&frozenInverse);
	auto vp = XMLoadFloat4x4(&view.ViewProjection);
	XMVECTOR corners[8];
	for (int i = 0; i < 8; ++i)
		corners[i] = XMVector3Transform(FrustumCorner(i, inverse), vp);
	auto screen = [&](XMVECTOR v)
	{
		v /= XMVectorGetW(v);
		return ImVec2((1+XMVectorGetX(v))*GetWidth()/2, (1-XMVectorGetY(v))*GetHeight()/2);
	};
	auto draw = ImGui::GetBackgroundDrawList();
	for (int i = 0; i < 8; ++i)
		for (int bit : {1,2,4})
		{
			if (i & bit) continue;
			auto a = corners[i], b = corners[i|bit];
			float za = XMVectorGetZ(a), zb = XMVectorGetZ(b);
			if (za < 0 && zb < 0) continue;
			if (za < 0) a = XMVectorLerp(a,b,za/(za-zb));
			if (zb < 0) b = XMVectorLerp(b,a,zb/(zb-za));
			draw->AddLine(screen(a), screen(b), IM_COL32(19,55,60,185), 5);
			draw->AddLine(screen(a), screen(b), IM_COL32(255,231,125,255), 2);
		}
}

void GPUCulling::OnUpdate()
{
	if (finished) return; // ApplicationWin32 also ticks on WM_QUIT.
	++frame;
	if (benchmark) SelectBenchmark();
	ReadStats();
	ImguiManager::Get().NewFrame();
	if (test) SelectTest();
	if (!clean && !test)
	{
		ImGui::SetNextWindowPos(ImVec2(18,18), ImGuiCond_Once);
		ImGui::Begin("GPU Driven  /  01", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
		ImGui::PushItemWidth(220);
		if (ImGui::Combo("Scene", &scene, "Eight trees\0All visible\0None visible\0Forest\0")) ResetView();
		if (scene == Forest)
		{
			int previousCount = forestCount;
			ImGui::SliderInt("Trees", &forestCount, 1, Capacity);
			forestCount = std::clamp(forestCount, 1, int(Capacity));
			if (ImGui::Button("16K")) forestCount = 16384;
			ImGui::SameLine();
			if (ImGui::Button("64K")) forestCount = 65536;
			ImGui::SameLine();
			if (ImGui::Button("256K")) forestCount = 262144;
			ImGui::SameLine();
			if (ImGui::Button("1M")) forestCount = Capacity;
			ImGui::SameLine();
			if (ImGui::Button("Article (16K / 85)"))
			{
				forestCount = 16384;
				forestDistance = BenchmarkDistance;
				enabled = true;
				ResetView();
			}
			if (previousCount != forestCount && overviewFar > 0 && !freeze) Overview();
			if (overviewFar > 0)
				ImGui::TextDisabled("Overview far plane: %.0f (auto)", overviewFar);
			else if (freeze)
				ImGui::TextDisabled("View distance: %d (frozen)", forestDistance);
			else
			{
				// This ImGui version supports logarithmic response only on float sliders.
				float distance = float(forestDistance);
				if (ImGui::SliderFloat("View distance", &distance, MinDistance, MaxDistance,
					"%.0f", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp))
					forestDistance = int(roundf(distance));
			}
		}
		ImGui::Combo("Mode", &mode, "CPU Direct Draw\0CPU Indirect Draw\0GPU Culling + Indirect\0");
		ImGui::PopItemWidth();
		ImGui::Checkbox("Frustum culling", &enabled);
		bool nextFreeze = freeze;
		if (ImGui::Checkbox("Freeze Culling Camera", &nextFreeze) && nextFreeze)
			UpdateCamera();
		freeze = nextFreeze;
		ImGui::Checkbox("Show frustum", &show);
		if (ImGui::Button("Reset camera")) ResetView();
		ImGui::SameLine();
		if (ImGui::Button("Overview")) Overview();
		ImGui::SameLine();
		if (ImGui::Button("Freeze + overview")) FreezeOverview();
		ImGui::Separator();
		ImGui::Text("Trees: %d   Tree draws: 1", scene == Forest ? forestCount : 8);
		if (lastFrame) ImGui::Text("Visible: %u / %u  (frame %u)", lastCount,lastTotal,lastFrame);
		ImGui::TextDisabled("WASD / QE   RMB look   Shift fast");
		ImGui::End();
		profiler.Panel(vsync);

		auto& io = ImGui::GetIO();
		if (io.MouseDown[1] && !io.WantCaptureMouse)
		{
			yaw += io.MouseDelta.x*.004f;
			pitch = std::clamp(pitch-io.MouseDelta.y*.004f, -1.54f, 1.54f);
		}
		if (!io.WantCaptureKeyboard)
		{
			float step = std::min(io.DeltaTime,.1f)*(io.KeyShift ? 35.f : 8.f);
			if (overviewFar > 0) step *= std::max(1.f, overviewFar / 160);
			float f = step*(ImGui::IsKeyDown('W')-ImGui::IsKeyDown('S'));
			float r = step*(ImGui::IsKeyDown('D')-ImGui::IsKeyDown('A'));
			eye.x += sinf(yaw)*f + cosf(yaw)*r;
			eye.z += cosf(yaw)*f - sinf(yaw)*r;
			eye.y = std::max(.3f,eye.y + step*(ImGui::IsKeyDown('E')-ImGui::IsKeyDown('Q')));
		}
	}
	UpdateCamera();
	profiler.BeginFrame(frame, scene, mode, cull.CandidateCount, enabled, vsync, freeze, show,
		overviewFar > 0 ? 0 : UINT(farZ));
	if (show) ShowFrustum();
}

void GPUCulling::SelectBenchmark()
{
	// Four paths, two candidate counts. Rotate the starting path each round.
	const UINT block = (frame - 1) / FrameProfiler::BlockFrames;
	const UINT path = (block % 4 + block / 8) % 4;
	forestCount = (block / 4) % 2 ? 65536 : 16384;
	mode = path < GPU ? int(path) : GPU;
	enabled = path != 3;
}

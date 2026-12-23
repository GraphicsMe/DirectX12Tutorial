#include "LODBatching.h"
#include "ImguiManager.h"
#include <algorithm>
#include <cstdlib>
#include <random>
#include <string>
#include <sstream>

using namespace DirectX;

LODBatching::LODBatching(const GameDesc& desc, int argc, char** argv) : FGame(desc)
{
	bool overview = false, overviewOnly = false;
	// PIX 2104.20 accepts a single token for --command-line.
	std::vector<std::string> options;
	for (int i = 1; i < argc; ++i)
	{
		std::istringstream parts(argv[i]);
		std::string token;
		while (std::getline(parts, token, ',')) options.push_back(token);
	}
	for (const auto& option : options)
	{
		if (option == "--test") test = true;
		if (option == "--benchmark") benchmark = true;
		if (option == "--no-vsync") vsync = false;
		if (option == "--clean") clean = true;
		if (option == "--overview") overview = true;
		if (option == "--overview-only") overviewOnly = true;
		if (option.rfind("--trees=", 0) == 0)
			forestCount = std::clamp(std::atoi(option.c_str()+8), 1, int(Capacity));
		if (option.rfind("--distance=", 0) == 0)
			forestDistance = std::clamp(std::atoi(option.c_str()+11), MinDistance, MaxDistance);
		if (option == "--forest") scene = Forest;
		if (option == "--million") { scene = Forest; forestCount = Capacity; forestDistance = DefaultDistance; }
		if (option == "--article") { scene = Forest; forestCount = 16384; forestDistance = BenchmarkDistance; }
		if (option == "--all") scene = All;
		if (option == "--none") scene = None;
		if (option == "--camera-b") scene = CameraB;
		if (option == "--compact") layout = Compact;
		if (option == "--colors") colors = true;
		if (option == "--lod0") forced = 0;
		if (option == "--lod1") forced = 1;
		if (option == "--lod2") forced = 2;
		if (option == "--unculled") enabled = false;
	}
	if (benchmark && !test)
	{
		clean = true;
		vsync = overview = overviewOnly = false;
		scene = Forest;
		colors = false;
	}
	else benchmark = false;
	ResetView();
	if (overview) FreezeOverview();
	else if (overviewOnly) Overview();
}

void LODBatching::BuildTrees()
{
	struct Vertex { XMFLOAT3 position, color; };
	std::vector<Vertex> mesh;
	std::vector<UINT> triangles;
	// Faceted pine. Each ring shares vertices within a face only.
	int sides = 8;
	auto ring = [&](float base, float top, float radius, float upper, XMFLOAT3 color)
	{
		for (int i = 0; i < sides; ++i)
		{
			float angle = XM_2PI / sides;
			float a = i * angle, b = a + angle;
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
	// Append global indices. Each model starts with a unique marker vertex.
	for (UINT lod = 0; lod < 3; ++lod)
	{
		sides = lod == 0 ? 8 : lod == 1 ? 5 : 4;
		view.Markers[lod] = UINT(mesh.size());
		UINT start = UINT(triangles.size());
		ring(0, 1.55f, .15f, .095f, { .54f,.31f,.16f });
		ring(.72f, lod == 0 ? 2.52f : lod == 1 ? 3.05f : 4.f, 1.12f, 0, { .09f,.42f,.34f });
		if (lod == 0) ring(1.55f, 3.24f, .92f, 0, { .13f,.56f,.40f });
		if (lod < 2) ring(lod == 0 ? 2.31f : 1.88f, 4, .70f, 0, { .32f,.69f,.42f });
		ring(.01f, .01f, .94f, 0, { .35f,.51f,.32f });
		initial[lod] = { 0, lod, { UINT(triangles.size()) - start, 0, start, 0, 0 } };
	}
	vertices.Create(L"Pine vertices", UINT(mesh.size()), sizeof(Vertex), mesh.data());
	indices.Create(L"Pine indices", UINT(triangles.size()), sizeof(UINT), triangles.data());

	auto tree = [](float x, float z, float s, float tint)
	{
		return InstanceData{ {x,0,z,s}, {x,2*s,z,2.21f*s}, {tint,1,1.4f-.5f*tint,1} };
	};
	trees = { tree(-12,6,.8f,1), tree(-3.5f,8,1,1.45f), tree(12,6,1,1), tree(-8,-2,1,1),
			  tree(0,16,1,.72f), tree(7,-3,1,1), tree(5,11,1,1.16f), tree(-5,24,1,1) };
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
	visibleIDs.Create(L"VisibleInstanceIDs", 3 * Capacity, sizeof(UINT), nullptr, View::Structured, true);
	tickets.Create(L"LOD tickets", Capacity, sizeof(UINT), nullptr, View::Structured, true);
	indirectArgs.Create(L"IndirectArgs", 3, sizeof(Command), nullptr, View::Raw, true);
}

void LODBatching::ResetView()
{
	freeze = show = false;
	overviewFar = 0;
	eye = { 0, 3.1f, 0 };
	yaw = 0;
	pitch = -.13f;
	farZ = 18;
	highPx = scene == Forest ? 96.f : 344.f;
	mediumPx = scene == Forest ? 40.f : 238.f;
	if (scene == CameraB) eye.z = -.25f;
	if (scene == All) { eye = {0,12,-25}; pitch = -.30f; farZ = 65; }
	if (scene == None) { eye.z = 32; pitch = 0; }
	if (scene == Forest) { eye = {0,9,-26}; pitch = -.22f; }
}

void LODBatching::FreezeOverview()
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

void LODBatching::Overview()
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

void LODBatching::UpdateCamera()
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
	view.Frame = frame;
	view.ColorByLOD = colors;
	view.Eye = { eye.x, eye.y, eye.z, fog };
	if (!freeze)
	{
		frozenInverse = view.ClipToWorld;
		cull.EyeNear = { eye.x, eye.y, eye.z, .25f };
		XMStoreFloat4(&cull.ForwardScale, forward);
		cull.ForwardScale.w = float(GetHeight()) / tanf(XM_PIDIV4 / 2);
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
	cull.HighPx = highPx;
	cull.MediumPx = mediumPx;
	cull.ForcedLOD = forced;
}

void LODBatching::ShowFrustum()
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

static const ImVec4 palette[] = {{.2f,.9f,.55f,1},{1,.65f,.25f,1},{.45f,.7f,1,1}};

void LODBatching::SmallPanel()
{
	ImGui::SetNextWindowPos(ImVec2(GetWidth()*.5f, float(GetHeight())-14), ImGuiCond_Always, ImVec2(.5f,1));
	ImGui::SetNextWindowSize(ImVec2(870, 94));
	ImGui::Begin("LOD comparison", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
	if (ImGui::RadioButton("Camera A", scene == CameraA)) { scene = CameraA; ResetView(); }
	ImGui::SameLine();
	if (ImGui::RadioButton("Camera B", scene == CameraB)) { scene = CameraB; ResetView(); }
	ImGui::SameLine();
	if (ImGui::Button("Forest")) { scene = Forest; ResetView(); }
	ImGui::SameLine(290);
	ImGui::RadioButton("Fixed", &layout, Fixed);
	ImGui::SameLine();
	ImGui::RadioButton("Compact", &layout, Compact);
	ImGui::SameLine();
	ImGui::Checkbox("Color by LOD", &colors);
	ImGui::SameLine(713);
	if (ImGui::Button("More controls...")) fullPanel = true;
	ImGui::Separator();
	if (lastFrame && lastTotal == 8)
	{
		for (UINT k = 0; k < 3; ++k)
		{
			const auto& cmd = last[k];
			std::string ids;
			for (UINT j = 0; j < cmd.draw.InstanceCount && j < 8 && cmd.batchOffset < std::size(lastIDs) - j; ++j)
				ids += " " + std::to_string(lastIDs[cmd.batchOffset+j]);
			if (k) ImGui::SameLine(8.f + 290.f*k);
			ImGui::TextColored(palette[k], "LOD %u   offset %2u   IDs %s", k, cmd.batchOffset,
				ids.empty() ? "-" : ids.c_str());
		}
		ImGui::TextDisabled("Frame %u   /   %s   /   1 ExecuteIndirect   /   3 draws   /   8 candidates",
			lastFrame, lastLayout == Compact ? "Compact" : "Fixed");
	}
	ImGui::End();
}

void LODBatching::FullPanel()
{
	ImGui::SetNextWindowPos(ImVec2(18,18), ImGuiCond_Once);
	ImGui::SetNextWindowSizeConstraints(ImVec2(330, scene == Forest ? 510.f : 440.f), ImVec2(640,680));
	ImGui::Begin("GPU Driven  /  02", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
	ImGui::PushItemWidth(220);
	if (ImGui::Combo("Scene", &scene, "A  /  Eight trees\0B  /  Back 0.25 m\0All visible\0None visible\0Forest\0")) ResetView();
	if (ImGui::Button("Camera A")) { scene = CameraA; fullPanel = false; ResetView(); }
	ImGui::SameLine();
	if (ImGui::Button("Camera B")) { scene = CameraB; fullPanel = false; ResetView(); }
	ImGui::SameLine();
	if (ImGui::Button("Forest")) { scene = Forest; ResetView(); }
	if (scene == CameraA || scene == CameraB)
	{
		ImGui::SameLine();
		if (ImGui::Button("Less")) fullPanel = false;
	}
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
	ImGui::Combo("Layout", &layout, "Fixed ranges\0Compact (prefix sum)\0");
	ImGui::Combo("LOD", &forced, "LOD 0 only\0LOD 1 only\0LOD 2 only\0Automatic\0");
	if (forced == 3)
	{
		ImGui::SliderFloat("High (px)", &highPx, 2, 600, "%.1f", ImGuiSliderFlags_AlwaysClamp);
		highPx = std::clamp(highPx, 2.f, 600.f);
		ImGui::SliderFloat("Medium (px)", &mediumPx, 1, highPx-1, "%.1f", ImGuiSliderFlags_AlwaysClamp);
		mediumPx = std::clamp(mediumPx, 1.f, highPx-1);
	}
	ImGui::Checkbox("Color by LOD", &colors);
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
	if (lastFrame)
	{
		UINT active = 0, total = 0, input = 0;
		ImGui::Text("%s  /  frame %u", lastLayout == Compact ? "Compact" : "Fixed", lastFrame);
		ImGui::TextDisabled("Group      Count     Offset  Index/mesh");
		for (UINT k = 0; k < 3; ++k)
		{
			const auto& cmd = last[k];
			UINT count = cmd.draw.InstanceCount;
			active += count > 0;
			total += count;
			input += count * cmd.draw.IndexCountPerInstance;
			ImGui::TextColored(palette[k], "LOD %u  %9u  %9u  %7u",
				cmd.lod, count, cmd.batchOffset, cmd.draw.IndexCountPerInstance);
		}
		ImGui::Text("Visible %u / %u   Indices %u", total, lastTotal, input);
		ImGui::Text("1 ExecuteIndirect   3 draws   %u nonempty", active);
	}
	ImGui::TextDisabled("WASD / QE   RMB look   Shift fast");
	ImGui::End();
	profiler.Panel(vsync);
}

void LODBatching::OnUpdate()
{
	if (finished) return; // ApplicationWin32 also ticks on WM_QUIT.
	++frame;
	if (benchmark) SelectBenchmark();
	ReadStats();
	ImguiManager::Get().NewFrame();
	if (test) SelectTest();
	if (!clean && !test)
	{
		if (!fullPanel && (scene == CameraA || scene == CameraB)) SmallPanel();
		else FullPanel();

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
	int path = layout == Compact ? 2 : (forced == 0 ? 0 : 1);
	profiler.BeginFrame(frame, scene + 8 * forced + 32 * int(colors), path, cull.CandidateCount, enabled, vsync, freeze, show,
		overviewFar > 0 ? 0 : UINT(farZ));
	if (show) ShowFrustum();
}

void LODBatching::SelectBenchmark()
{
	// Two camera presets, three paths, six rotations.
	UINT block = (frame - 1) / FrameProfiler::BlockFrames;
	UINT path = (block % 3 + block / 6) % 3;
	bool large = (block / 3) % 2 != 0;
	forestCount = large ? int(Capacity) : 16384;
	forestDistance = large ? DefaultDistance : BenchmarkDistance;
	layout = path == 2 ? Compact : Fixed;
	forced = path == 0 ? 0 : 3;
	enabled = true;
}

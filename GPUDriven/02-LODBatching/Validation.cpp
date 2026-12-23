#include "LODBatching.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

// Tests wait for the draw before advancing the camera. Each layout sees
// the same cases, including nonzero -> zero and non-multiple-of-64 counts.
void LODBatching::SelectTest()
{
	const UINT step = (frame - 1) % 19;
	layout = frame <= 19 ? Fixed : Compact;
	scene = CameraA;
	forced = 3;
	enabled = true;
	forestDistance = DefaultDistance;
	switch (step)
	{
	case 1: scene = CameraB; break;
	case 3: scene = None; break;
	case 4: scene = All; break;
	case 5: case 6: case 7:
		forced = step - 5;
		enabled = false;
		break;
	case 8: scene = Forest; forestCount = 1; break;
	case 9: scene = Forest; forestCount = 65; enabled = false; break;
	case 10: scene = Forest; forestCount = 16384; forestDistance = BenchmarkDistance; break;
	case 11: scene = Forest; forestCount = 65536; break;
	case 12: case 13: scene = Forest; forestCount = Capacity; break;
	case 14: scene = CameraB; break;
	case 15: case 16: case 17: enabled = false; break;
	case 18: scene = Forest; forestCount = Capacity; forced = 0; break;
	}
	ResetView();
	if (step == 14) { highPx = 405; mediumPx = 404; } // empty middle
	if (step == 13)
	{
		UpdateCamera();
		CullData before = cull;
		FreezeOverview();
		UpdateCamera();
		failed |= memcmp(&before, &cull, sizeof(cull)) != 0;
	}
	if (step == 15 || step == 16)
	{
		// Synthetic projection: ID 1 has z = 8, scale = 8, diameter = 2.21.
		// IDs 3 and 5 are behind the near plane and must select LOD 0.
		UpdateCamera();
		freeze = true;
		cull.EyeNear = {0, 0, 0, .25f};
		cull.ForwardScale = {0, 0, 1, 8};
		highPx = step == 15 ? 2.21f : 4.f;
		mediumPx = step == 15 ? 1.f : 2.21f;
	}
	if (step == 17)
	{
		// IDs 1 and 0 have equal depth for forward (-4,0,17).
		// Different radii must put them in different groups. ID 5 lies behind
		// the near plane, where even a high pixel threshold selects LOD 0.
		UpdateCamera();
		freeze = true;
		float inv = 1.f / sqrtf(305.f);
		cull.EyeNear = {0, 0, 0, .25f};
		cull.ForwardScale = {-4 * inv, 0, 17 * inv, 100};
		highPx = 500;
		mediumPx = 23;
	}
}

void LODBatching::Validate(const void* data)
{
	++checked;
	const UINT n = cull.CandidateCount;
	const UINT slots = layout == Compact ? n : 3 * n;
	const auto* reset = static_cast<const Command*>(data) + 3;
	const auto* ids = reinterpret_cast<const UINT*>(reset + 3);
	const auto* vs = ids + slots;
	const auto& source = Data();
	bool ok = memcmp(reset, initial.data(), sizeof(initial)) == 0;

	// Independent reference: one expected group per ID. Consume each ID
	// once, irrespective of the scheduling order of shader invocations.
	std::vector<int> expected(n, -1);
	UINT counts[3] = {};
	for (UINT id = 0; id < n; ++id)
	{
		const auto& b = source[id].Bounds;
		bool outside = false;
		if (cull.EnableCulling)
			for (const auto& plane : cull.Planes)
				if (b.x*plane.x + b.y*plane.y + b.z*plane.z + plane.w < -b.w)
				{
					outside = true;
					break;
				}
		if (outside) continue;
		const auto& e = cull.EyeNear;
		const auto& f = cull.ForwardScale;
		float z = (b.x-e.x)*f.x + (b.y-e.y)*f.y + (b.z-e.z)*f.z;
		UINT lod = cull.ForcedLOD;
		if (lod == 3)
		{
			lod = 0;
			if (z > b.w + e.w)
			{
				float px = b.w * f.w / z;
				if (px < cull.HighPx) lod = px < cull.MediumPx ? 2 : 1;
			}
		}
		expected[id] = lod;
		++counts[lod];
	}
	UINT step = (frame - 1) % 19;
	if (step == 0 || step == 2) ok &= expected == std::vector<int>{-1,0,-1,-1,1,-1,0,-1};
	if (step == 1) ok &= expected == std::vector<int>{-1,0,-1,-1,2,-1,1,-1};
	if (step == 14) ok &= counts[0] == 1 && counts[1] == 0 && counts[2] == 2;
	if (step == 17) ok &= expected[1] == 1 && expected[0] == 2 && expected[5] == 0;
	if (step == 15 || step == 16) ok &= expected[1] == int(step-15) && expected[3] == 0 && expected[5] == 0;
	UINT total = counts[0] + counts[1] + counts[2];
	if (scene == None) ok &= total == 0;
	if (scene == All || !enabled) ok &= total == n;

	printf("frame=%u layout=%s scene=%d N=%u distance=%u visible=%u", frame,
		layout == Compact ? "compact" : "fixed", scene, n, UINT(farZ), total);
	UINT offset = 0, input = 0;
	const UINT lengths[] = {144,75,48}, starts[] = {0,144,219};
	for (UINT k = 0; k < 3; ++k)
	{
		UINT base = layout == Compact ? offset : k*n;
		offset += counts[k];
		Command ref{base, k, {lengths[k], counts[k], starts[k], 0, 0}};
		const Command& cmd = last[k];
		printf(" L%u=%u@%u", k, cmd.draw.InstanceCount, cmd.batchOffset);
		if (memcmp(&cmd, &ref, sizeof(ref)) != 0 ||
			base > slots || counts[k] > slots - base)
		{
			ok = false;
			continue;
		}
		input += counts[k] * lengths[k];
		for (UINT j = 0; j < counts[k]; ++j)
		{
			UINT slot = base + j, id = ids[slot];
			if (n == 8) printf(" %u", id);
			UINT tag = (frame << 24) | (k << 22) | (k << 20) | id;
			const auto* record = vs + 4 * slot;
			if (id >= n || expected[id] != int(k) || record[3] != tag ||
				memcmp(record, &source[id].PositionScale, 3*sizeof(float)) != 0)
			{
				fprintf(stderr, "Mismatch frame=%u lod=%u slot=%u id=%u tag=%08x\n",
					frame, k, slot, id, record[3]);
				ok = false;
				break;
			}
			expected[id] = -1;
		}
	}
	ok &= std::all_of(expected.begin(), expected.end(), [](int v) { return v == -1; });
	printf(" indices=%u %s\n", input, ok ? "PASS" : "FAIL");
	failed |= !ok;
}

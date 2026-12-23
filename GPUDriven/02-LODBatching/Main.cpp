#include "LODBatching.h"
#include "ApplicationWin32.h"

int main(int argc, char** argv)
{
	// The shared renderer loads ../Resources relative to the working directory.
	if (!SetCurrentDirectoryW(SAMPLE_ROOT))
		return 1;

	GameDesc desc{ L"GPU Driven 02  |  LOD Batching", 1280, 720 };
	LODBatching demo(desc, argc, argv);
	ApplicationWin32::Get().Run(&demo);
	return demo.Passed() ? 0 : 1;
}

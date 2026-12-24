set(shaders Shaders/BatchLayout.hlsli Shaders/Common.hlsli Shaders/CullingCS.hlsl Shaders/Scatter.hlsl Shaders/Instancing.hlsl)
set_source_files_properties(${shaders} PROPERTIES VS_TOOL_OVERRIDE "None" HEADER_FILE_ONLY TRUE)
add_executable(GPUDriven02 Main.cpp LODBatching.cpp LODBatching.h Validation.cpp Scene.cpp FrameProfiler.cpp FrameProfiler.h ${shaders})
target_link_libraries(GPUDriven02 PRIVATE DirectX12Lib)
target_compile_features(GPUDriven02 PRIVATE cxx_std_17)
target_compile_definitions(GPUDriven02 PRIVATE SAMPLE_ROOT=L"${CMAKE_SOURCE_DIR}/GPUDriven")
set_target_properties(GPUDriven02 PROPERTIES FOLDER GPUDriven
	VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/GPUDriven")

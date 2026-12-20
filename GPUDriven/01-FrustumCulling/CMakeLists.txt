set(shaders Shaders/Common.hlsli Shaders/CullingCS.hlsl Shaders/Instancing.hlsl)
set_source_files_properties(${shaders} PROPERTIES VS_TOOL_OVERRIDE "None" HEADER_FILE_ONLY TRUE)
add_executable(GPUDriven01 Main.cpp GPUCulling.cpp GPUCulling.h Scene.cpp FrameProfiler.cpp FrameProfiler.h ${shaders})
target_link_libraries(GPUDriven01 PRIVATE DirectX12Lib)
target_compile_features(GPUDriven01 PRIVATE cxx_std_17)
target_compile_definitions(GPUDriven01 PRIVATE SAMPLE_ROOT=L"${CMAKE_SOURCE_DIR}/GPUDriven")
set_target_properties(GPUDriven01 PROPERTIES FOLDER GPUDriven
	VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/GPUDriven")

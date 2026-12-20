#include "GpuBuffer.h"
#include "D3D12RHI.h"
#include "CommandContext.h"

FGpuBuffer::FGpuBuffer()
	: m_BufferSize(0)
	, m_ElementSize(0)
	, m_ElementCount(0)
{
	m_ResourceFlags = D3D12_RESOURCE_FLAG_NONE;
	m_UAV.ptr = D3D12_CPU_VIRTUAL_ADDRESS_UNKNOWN;
	m_SRV.ptr = D3D12_CPU_VIRTUAL_ADDRESS_UNKNOWN;
}

void FGpuBuffer::Create(const std::wstring& Name, uint32_t NumElements, uint32_t ElementSize,
	const void* InitData, View Type, bool AllowUAV)
{
	Destroy();
	Assert(NumElements && ElementSize && NumElements <= UINT32_MAX / ElementSize);
	Assert(Type == View::None || ElementSize % 4 == 0);
	Assert(!AllowUAV || Type != View::None);
	m_ResourceFlags = AllowUAV ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
	m_SRV.ptr = m_UAV.ptr = D3D12_CPU_VIRTUAL_ADDRESS_UNKNOWN;

	m_ElementCount = NumElements;
	m_ElementSize = ElementSize;
	m_BufferSize = NumElements * ElementSize;

	D3D12_RESOURCE_DESC ResDesc = DescribeBuffer();

	D3D12_HEAP_PROPERTIES HeapProps;
	HeapProps.Type = D3D12_HEAP_TYPE_DEFAULT;
	HeapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
	HeapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
	HeapProps.CreationNodeMask = 1;
	HeapProps.VisibleNodeMask = 1;

	ThrowIfFailed(D3D12RHI::Get().GetD3D12Device()->CreateCommittedResource(
		&HeapProps, D3D12_HEAP_FLAG_NONE,
		&ResDesc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&m_Resource)
	));
	InitializeState(D3D12_RESOURCE_STATE_COMMON);
	m_Resource->SetName(Name.c_str());
	if (Type != View::None)
	{
		auto& RHI = D3D12RHI::Get();
		bool Raw = Type == View::Raw;
		D3D12_SHADER_RESOURCE_VIEW_DESC SRV = {};
		SRV.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
		SRV.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		SRV.Format = Raw ? DXGI_FORMAT_R32_TYPELESS : DXGI_FORMAT_UNKNOWN;
		SRV.Buffer.NumElements = Raw ? m_BufferSize / 4 : NumElements;
		SRV.Buffer.StructureByteStride = Raw ? 0 : ElementSize;
		if (Raw) SRV.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
		m_SRV = RHI.AllocateDescriptor(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		RHI.GetD3D12Device()->CreateShaderResourceView(m_Resource.Get(), &SRV, m_SRV);
		if (AllowUAV)
		{
			D3D12_UNORDERED_ACCESS_VIEW_DESC UAV = {};
			UAV.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
			UAV.Format = SRV.Format;
			UAV.Buffer.NumElements = SRV.Buffer.NumElements;
			UAV.Buffer.StructureByteStride = SRV.Buffer.StructureByteStride;
			if (Raw) UAV.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
			m_UAV = RHI.AllocateDescriptor(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
			RHI.GetD3D12Device()->CreateUnorderedAccessView(m_Resource.Get(), nullptr, &UAV, m_UAV);
		}
	}

	m_GpuAddress = m_Resource->GetGPUVirtualAddress();
	if (InitData)
	{
		FCommandContext::InitializeBuffer(*this, InitData, m_BufferSize);
	}
}

D3D12_VERTEX_BUFFER_VIEW FGpuBuffer::VertexBufferView(size_t Offset, uint32_t Size, uint32_t Stride) const
{
	D3D12_VERTEX_BUFFER_VIEW VBView;
	VBView.BufferLocation = m_GpuAddress + Offset;
	VBView.SizeInBytes = Size;
	VBView.StrideInBytes = Stride;
	return VBView;
}

D3D12_INDEX_BUFFER_VIEW FGpuBuffer::IndexBufferView(size_t Offset, uint32_t Size, bool b32Bit /*= false*/) const
{
	D3D12_INDEX_BUFFER_VIEW IBView;
	IBView.BufferLocation = m_GpuAddress + Offset;
	IBView.Format = b32Bit ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
	IBView.SizeInBytes = Size;
	return IBView;
}


D3D12_RESOURCE_DESC FGpuBuffer::DescribeBuffer()
{
	Assert(m_BufferSize != 0);

	D3D12_RESOURCE_DESC Desc = {};
	Desc.Alignment = 0;
	Desc.DepthOrArraySize = 1;
	Desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
	Desc.Flags = m_ResourceFlags;
	Desc.Format = DXGI_FORMAT_UNKNOWN;
	Desc.Width = (UINT64)m_BufferSize;
	Desc.Height = 1;
	Desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
	Desc.MipLevels = 1;
	Desc.SampleDesc.Count = 1;
	Desc.SampleDesc.Quality = 0;
	return Desc;
}

void FConstBuffer::CreateUpload(const std::wstring& Name, uint32_t Size)
{
	Destroy();

	//CB size is required to be 256 - byte aligned.
	Size = AlignUp(Size, 256);

	m_ElementCount = 1;
	m_ElementSize = Size;
	m_BufferSize = Size;

	D3D12_RESOURCE_DESC ResDesc = DescribeBuffer();

	D3D12_HEAP_PROPERTIES HeapProps;
	HeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;
	HeapProps.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
	HeapProps.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
	HeapProps.CreationNodeMask = 1;
	HeapProps.VisibleNodeMask = 1;

	ThrowIfFailed(D3D12RHI::Get().GetD3D12Device()->CreateCommittedResource(
		&HeapProps, D3D12_HEAP_FLAG_NONE,
		&ResDesc, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_Resource)
	));

	InitializeState(D3D12_RESOURCE_STATE_GENERIC_READ);

	m_GpuAddress = m_Resource->GetGPUVirtualAddress();

	Map();
}

D3D12_CPU_DESCRIPTOR_HANDLE FConstBuffer::CreateConstantBufferView(uint32_t Offset, uint32_t Size)
{
	Assert(Offset + Size <= m_BufferSize);

	//CB size is required to be 256 - byte aligned.
	Size = AlignUp(Size, 256);

	D3D12_CONSTANT_BUFFER_VIEW_DESC CBVDesc;
	CBVDesc.BufferLocation = m_GpuAddress + (size_t)Offset;
	CBVDesc.SizeInBytes = Size;

	D3D12_CPU_DESCRIPTOR_HANDLE hCBV = D3D12RHI::Get().AllocateDescriptor(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
	D3D12RHI::Get().GetD3D12Device()->CreateConstantBufferView(&CBVDesc, hCBV);
	return hCBV;
}

void* FConstBuffer::Map()
{
	if (m_MappedData == nullptr)
	{
		m_Resource->Map(0, nullptr, &m_MappedData);
	}
	return m_MappedData;
}

void FConstBuffer::Unmap()
{
	if (m_MappedData == nullptr)
	{
		m_Resource->Unmap(0, nullptr);
		m_MappedData = nullptr;
	}
}

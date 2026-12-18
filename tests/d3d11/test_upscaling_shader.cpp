#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>
#include "streaming/video/ffmpeg-renderers/d3d11upscalingshader.h"

using Microsoft::WRL::ComPtr;

int main()
{
    ComPtr<ID3D11Device> device;
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1,
            D3D11_SDK_VERSION, device.GetAddressOf(), nullptr, nullptr))) {
        std::fprintf(stderr, "Could not create WARP D3D11 device\n"); return 1;
    }
    const D3D_SHADER_MACRO macros[] = {{"UPSCALE_ARRAY_VIEW", "1"}, {nullptr, nullptr}};
    for (int array = 0; array <= 1; ++array) {
        ComPtr<ID3DBlob> bytes, errors;
        if (FAILED(D3DCompile(kD3D11UpscalingShader, sizeof(kD3D11UpscalingShader)-1,
                "test", array ? macros : nullptr, nullptr, "main", "ps_5_0",
                D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, bytes.GetAddressOf(), errors.GetAddressOf()))) {
            if (errors) std::fwrite(errors->GetBufferPointer(), 1, errors->GetBufferSize(), stderr);
            return 2;
        }
        ComPtr<ID3D11PixelShader> shader;
        if (FAILED(device->CreatePixelShader(bytes->GetBufferPointer(), bytes->GetBufferSize(),
                nullptr, shader.GetAddressOf()))) return 3;
        ComPtr<ID3D11ShaderReflection> reflection;
        if (FAILED(D3DReflect(bytes->GetBufferPointer(), bytes->GetBufferSize(),
                IID_ID3D11ShaderReflection, reinterpret_cast<void**>(reflection.GetAddressOf())))) return 4;
        auto* buffer = reflection->GetConstantBufferByName("CSC_CONST_BUF");
        D3D11_SHADER_BUFFER_DESC b{};
        if (FAILED(buffer->GetDesc(&b)) || b.Size != 96) {
            std::fprintf(stderr, "Unexpected constant buffer size: %u\n", b.Size); return 5;
        }
        const struct { const char* name; UINT offset; } fields[] = {
            {"cscMatrix", 0}, {"offsets", 48}, {"chromaOffset", 64},
            {"chromaTexMax", 72}, {"activeLumaSize", 80}, {"cubicCoefficient", 88}
        };
        for (auto field : fields) {
            D3D11_SHADER_VARIABLE_DESC v{};
            if (FAILED(buffer->GetVariableByName(field.name)->GetDesc(&v)) || v.StartOffset != field.offset)
                return 6;
        }
        const char* resourceNames[] = {"luminancePlane", "chrominancePlane"};
        for (const char* name : resourceNames) {
            D3D11_SHADER_INPUT_BIND_DESC desc{};
            if (FAILED(reflection->GetResourceBindingDescByName(name, &desc)) ||
                desc.Dimension != (array ? D3D_SRV_DIMENSION_TEXTURE2DARRAY : D3D_SRV_DIMENSION_TEXTURE2D))
                return 7;
        }
        std::printf("D3D11 %s shader compile, reflection and WARP creation passed\n", array ? "array" : "2D");
    }
    return 0;
}

// SPDX-License-Identifier: GPL-3.0-or-later
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>
#include <stdexcept>
#include "streaming/video/ffmpeg-renderers/tinylumamodel.h"
#include "streaming/video/ffmpeg-renderers/d3d11tinyneuralsr.h"
using Microsoft::WRL::ComPtr;
static void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) { std::fprintf(stderr,"%s: 0x%08lx\n",what,(unsigned long)hr); throw std::runtime_error(what); }
}
static std::vector<float> reference(const std::vector<float>& src, int w, int h){
    std::vector<float> out(w*h*4);
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){
        float c=src[y*w+x], features[9], hidden[8];
        for(int j=0;j<3;j++)for(int i=0;i<3;i++)
            features[j*3+i]=src[std::clamp(y+j-1,0,h-1)*w+std::clamp(x+i-1,0,w-1)]-c;
        for(int j=0;j<8;j++){
            float z=kTinyLumaWeights[j*10+9];
            for(int i=0;i<9;i++)z+=kTinyLumaWeights[j*10+i]*features[i];
            hidden[j]=std::max(0.0f,z);
        }
        for(int p=0;p<4;p++){
            float z=c+kTinyLumaWeights[80+p*9+8];
            for(int j=0;j<8;j++)z+=kTinyLumaWeights[80+p*9+j]*hidden[j];
            out[(y*2+p/2)*w*2+x*2+p%2]=std::clamp(z,0.0f,1.0f);
        }
    }
    return out;
}
int main(){
    try {
        ComPtr<ID3D11Device> d;
        ComPtr<ID3D11DeviceContext> ctx;
        D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
        check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,&level,1,D3D11_SDK_VERSION,d.GetAddressOf(),nullptr,ctx.GetAddressOf()),"WARP device");
        ComPtr<ID3DBlob> bytes, errors;
        HRESULT hr=D3DCompile(kTinyLumaCompute,sizeof(kTinyLumaCompute)-1,"tiny",nullptr,nullptr,"main","cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,bytes.GetAddressOf(),errors.GetAddressOf());
        if(FAILED(hr)&&errors)std::fwrite(errors->GetBufferPointer(),1,errors->GetBufferSize(),stderr);
        check(hr,"compute compilation");
        ComPtr<ID3D11ComputeShader> shader;
        check(d->CreateComputeShader(bytes->GetBufferPointer(),bytes->GetBufferSize(),nullptr,shader.GetAddressOf()),"compute shader");
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth=sizeof(kTinyLumaWeights); bd.Usage=D3D11_USAGE_IMMUTABLE;
        bd.BindFlags=D3D11_BIND_SHADER_RESOURCE;bd.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;bd.StructureByteStride=sizeof(float);
        D3D11_SUBRESOURCE_DATA weights{};weights.pSysMem=kTinyLumaWeights;
        ComPtr<ID3D11Buffer> buf;
        check(d->CreateBuffer(&bd,&weights,buf.GetAddressOf()),"weights");
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format=DXGI_FORMAT_UNKNOWN;sd.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;sd.Buffer.NumElements=116;
        ComPtr<ID3D11ShaderResourceView> ws;
        check(d->CreateShaderResourceView(buf.Get(),&sd,ws.GetAddressOf()),"weights SRV");
        for(int scenario=0;scenario<3;scenario++){
            // Non-multiple-of-eight dimensions also verify dispatch edge guards.
            const int w=scenario==2?1:13,h=scenario==2?1:9;
            std::vector<float> src(w*h);
            for(int y=0;y<h;y++)for(int x=0;x<w;x++) src[y*w+x]=scenario==0?0.5f:float((x*13+y*7)%31)/30.0f;
            auto expected=reference(src,w,h);
            D3D11_TEXTURE2D_DESC td{};
            td.Width=w;td.Height=h;td.MipLevels=1;td.ArraySize=1;td.Format=DXGI_FORMAT_R32_FLOAT;td.SampleDesc.Count=1;
            td.Usage=D3D11_USAGE_IMMUTABLE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA init{};init.pSysMem=src.data();init.SysMemPitch=w*sizeof(float);
            ComPtr<ID3D11Texture2D> input,output,staging;
            check(d->CreateTexture2D(&td,&init,input.GetAddressOf()),"input");
            ComPtr<ID3D11ShaderResourceView> in;
            check(d->CreateShaderResourceView(input.Get(),nullptr,in.GetAddressOf()),"input SRV");
            td.Width=w*2;td.Height=h*2;td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
            check(d->CreateTexture2D(&td,nullptr,output.GetAddressOf()),"output");
            ComPtr<ID3D11UnorderedAccessView> uav;
            check(d->CreateUnorderedAccessView(output.Get(),nullptr,uav.GetAddressOf()),"output UAV");
            td.Usage=D3D11_USAGE_STAGING;td.BindFlags=0;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            check(d->CreateTexture2D(&td,nullptr,staging.GetAddressOf()),"readback");
            ID3D11ShaderResourceView* views[]={in.Get(),ws.Get()};ID3D11UnorderedAccessView* targets[]={uav.Get()};
            ctx->CSSetShader(shader.Get(),nullptr,0);ctx->CSSetShaderResources(0,2,views);ctx->CSSetUnorderedAccessViews(0,1,targets,nullptr);
            ctx->Dispatch((w+7)/8,(h+7)/8,1);
            ID3D11ShaderResourceView* empty[]={nullptr,nullptr};ID3D11UnorderedAccessView* noTargets[]={nullptr};
            ctx->CSSetShaderResources(0,2,empty);ctx->CSSetUnorderedAccessViews(0,1,noTargets,nullptr);
            ctx->CopyResource(staging.Get(),output.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            check(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped),"readback map");
            float maxError=0;bool valid=true;
            for(int y=0;y<h*2;y++){
                auto row=reinterpret_cast<const float*>(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch);
                for(int x=0;x<w*2;x++){
                    float err=std::abs(row[x]-expected[y*w*2+x]);
                    if(!std::isfinite(row[x])||row[x]<0||row[x]>1||err>0.0001f)valid=false;
                    maxError=std::max(maxError,err);
                }
            }
            ctx->Unmap(staging.Get(),0);
            std::printf("Scenario %d CPU/GPU max error %.8f\n",scenario,maxError);
            if(!valid)return 2;
        }
        puts("D3D11 tiny neural model compute and CPU/GPU parity passed");
        return 0;
    }catch(const std::exception&){return 1;}
}

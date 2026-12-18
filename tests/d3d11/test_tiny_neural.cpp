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
#include "streaming/video/ffmpeg-renderers/d3d11tinylumavideo.h"
#include "streaming/video/ffmpeg-renderers/d3d11tinyneuralpresent.h"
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
static void testPresentation(ID3D11Device* d, ID3D11DeviceContext* ctx,
        ID3D11ShaderResourceView* neural, ID3D11ShaderResourceView* original,
        const std::vector<float>& expected, int w,int h,int pw,int ph,bool array,float off,float scale) {
    const char vsSource[] =
        "struct Out { float4 pos:SV_POSITION; float2 tex:TEXCOORD0; };"
        "Out main(uint id:SV_VertexID) { float2 p=float2((id<<1)&2,id&2);"
        "Out o; o.pos=float4(p*float2(2,-2)+float2(-1,1),0,1); o.tex=p; return o; }";
    // Vertex shader writes normalized active coordinates. Scale them to the
    // original padded source using a matching test constant buffer in the VS.
    const char vsPadded[] =
        "cbuffer Scale:register(b0){float2 uvScale;float2 pad;};"
        "struct Out {float4 pos:SV_POSITION;float2 tex:TEXCOORD0;};"
        "Out main(uint id:SV_VertexID){float2 p=float2((id<<1)&2,id&2);"
        "Out o;o.pos=float4(p*float2(2,-2)+float2(-1,1),0,1);o.tex=p*uvScale;return o;}";
    (void)vsSource;
    ComPtr<ID3DBlob> vs,ps,errors;
    check(D3DCompile(vsPadded,sizeof(vsPadded)-1,"vs",nullptr,nullptr,"main","vs_5_0",0,0,vs.GetAddressOf(),nullptr),"presentation VS");
    const D3D_SHADER_MACRO macros[]={{"UPSCALE_ARRAY_VIEW","1"},{nullptr,nullptr}};
    HRESULT hr=D3DCompile(kTinyNeuralPresent,sizeof(kTinyNeuralPresent)-1,"ps",array?macros:nullptr,nullptr,"main","ps_5_0",0,0,ps.GetAddressOf(),errors.GetAddressOf());
    if(FAILED(hr)&&errors)std::fwrite(errors->GetBufferPointer(),1,errors->GetBufferSize(),stderr);
    check(hr,"presentation PS");
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    check(d->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,vertex.GetAddressOf()),"presentation VS object");
    check(d->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,pixel.GetAddressOf()),"presentation PS object");
    float vcb[4]={float(w)/pw,float(h)/ph,0,0};
    float pcb[24]={};pcb[0]=pcb[5]=pcb[10]=1;pcb[18]=pcb[19]=1;pcb[20]=float(w);pcb[21]=float(h);
    D3D11_BUFFER_DESC bd{};bd.Usage=D3D11_USAGE_IMMUTABLE;bd.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA init{};ComPtr<ID3D11Buffer> vb,pb;
    bd.ByteWidth=sizeof(vcb);init.pSysMem=vcb;check(d->CreateBuffer(&bd,&init,vb.GetAddressOf()),"VS constants");
    bd.ByteWidth=sizeof(pcb);init.pSysMem=pcb;check(d->CreateBuffer(&bd,&init,pb.GetAddressOf()),"PS constants");
    std::vector<unsigned char> chroma(pw*ph/2),decoy(pw*ph/2,0);
    for(size_t i=0;i<chroma.size();i+=2){chroma[i]=128;chroma[i+1]=192;}
    D3D11_TEXTURE2D_DESC td{};td.Width=pw/2;td.Height=ph/2;td.MipLevels=1;td.ArraySize=array?2:1;
    td.Format=DXGI_FORMAT_R8G8_UNORM;td.SampleDesc.Count=1;td.Usage=D3D11_USAGE_IMMUTABLE;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA cs[2]{};cs[0].pSysMem=array?decoy.data():chroma.data();cs[0].SysMemPitch=pw;
    cs[1].pSysMem=chroma.data();cs[1].SysMemPitch=pw;
    ComPtr<ID3D11Texture2D> ct,output,staging;
    check(d->CreateTexture2D(&td,cs,ct.GetAddressOf()),"chroma texture");
    D3D11_SHADER_RESOURCE_VIEW_DESC sv{};sv.Format=td.Format;
    sv.ViewDimension=array?D3D11_SRV_DIMENSION_TEXTURE2DARRAY:D3D11_SRV_DIMENSION_TEXTURE2D;
    if(array){sv.Texture2DArray.MipLevels=1;sv.Texture2DArray.FirstArraySlice=1;sv.Texture2DArray.ArraySize=1;}
    else sv.Texture2D.MipLevels=1;
    ComPtr<ID3D11ShaderResourceView> cv;check(d->CreateShaderResourceView(ct.Get(),&sv,cv.GetAddressOf()),"chroma SRV");
    td.Width=w*2;td.Height=h*2;td.ArraySize=1;td.Format=DXGI_FORMAT_R32G32B32A32_FLOAT;td.Usage=D3D11_USAGE_DEFAULT;td.BindFlags=D3D11_BIND_RENDER_TARGET;
    check(d->CreateTexture2D(&td,nullptr,output.GetAddressOf()),"presentation output");
    ComPtr<ID3D11RenderTargetView> rt;check(d->CreateRenderTargetView(output.Get(),nullptr,rt.GetAddressOf()),"presentation RTV");
    td.Usage=D3D11_USAGE_STAGING;td.BindFlags=0;td.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    check(d->CreateTexture2D(&td,nullptr,staging.GetAddressOf()),"presentation staging");
    D3D11_SAMPLER_DESC sampler{};sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sampler.ComparisonFunc=D3D11_COMPARISON_ALWAYS;
    sampler.MaxLOD=D3D11_FLOAT32_MAX;sampler.MaxAnisotropy=1;
    ComPtr<ID3D11SamplerState> sm;check(d->CreateSamplerState(&sampler,sm.GetAddressOf()),"presentation sampler");
    D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;
    ComPtr<ID3D11RasterizerState> rs;check(d->CreateRasterizerState(&rd,rs.GetAddressOf()),"presentation rasterizer");
    D3D11_VIEWPORT viewport{0,0,float(w*2),float(h*2),0,1};ctx->RSSetViewports(1,&viewport);ctx->RSSetState(rs.Get());
    ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vertex.Get(),nullptr,0);ctx->VSSetConstantBuffers(0,1,vb.GetAddressOf());
    ctx->PSSetShader(pixel.Get(),nullptr,0);ctx->PSSetConstantBuffers(0,1,pb.GetAddressOf());ctx->PSSetSamplers(0,1,sm.GetAddressOf());
    ID3D11ShaderResourceView* inputs[]={neural,cv.Get(),original};ctx->PSSetShaderResources(0,3,inputs);
    ctx->OMSetRenderTargets(1,rt.GetAddressOf(),nullptr);ctx->Draw(3,0);
    ctx->ClearState();ctx->CopyResource(staging.Get(),output.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};check(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped),"presentation readback");
    float maxError=0;bool valid=true;
    for(int y=0;y<h*2;y++){
        const auto row=reinterpret_cast<const float*>(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch);
        for(int x=0;x<w*2;x++){
            const float want[]={off+scale*expected[y*w*2+x],128.0f/255,192.0f/255,1};
            for(int c=0;c<4;c++){
                float e=std::abs(row[x*4+c]-want[c]);maxError=std::max(maxError,e);
                if(!std::isfinite(row[x*4+c])||e>0.0003f)valid=false;
            }
        }
    }
    ctx->Unmap(staging.Get(),0);
    std::printf("Neural presentation %s max error %.8f\n",array?"array":"2D",maxError);
    if(!valid)throw std::runtime_error("neural presentation parity failed");
}
static void testVideoAdapter(ID3D11Device* d, ID3D11DeviceContext* ctx) {
    TinyLumaVideoProcessor processor;
    check(processor.initialize(d, &D3DCompile),"video adapter setup");
    constexpr int w=13,h=9,pw=16,ph=12;
    for (int array=0;array<=1;++array) for (int limited=0;limited<=1;++limited) {
        const float off=limited?16.0f/255:0.0f, scale=limited?219.0f/255:1.0f;
        std::vector<unsigned char> data(pw*ph,255), decoy(pw*ph,0);
        std::vector<float> active(w*h);
        for(int y=0;y<h;y++)for(int x=0;x<w;x++){
            auto val=static_cast<unsigned char>((limited?16:0)+((x*13+y*7)%31)*(limited?219:255)/30);
            data[y*pw+x]=val;
            active[y*w+x]=std::clamp((val/255.0f-off)/scale,0.0f,1.0f);
        }
        auto expected=reference(active,w,h);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=pw;desc.Height=ph;desc.ArraySize=array?2:1;desc.MipLevels=1;
        desc.Format=DXGI_FORMAT_R8_UNORM;desc.SampleDesc.Count=1;
        desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init[2]{};
        init[0].pSysMem=array?decoy.data():data.data();init[0].SysMemPitch=pw;
        init[1].pSysMem=data.data();init[1].SysMemPitch=pw;
        ComPtr<ID3D11Texture2D> tex;
        check(d->CreateTexture2D(&desc,init,tex.GetAddressOf()),"padded video texture");
        D3D11_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format=DXGI_FORMAT_R8_UNORM;
        view.ViewDimension=array?D3D11_SRV_DIMENSION_TEXTURE2DARRAY:D3D11_SRV_DIMENSION_TEXTURE2D;
        if(array){view.Texture2DArray.MipLevels=1;view.Texture2DArray.FirstArraySlice=1;view.Texture2DArray.ArraySize=1;}
        else view.Texture2D.MipLevels=1;
        ComPtr<ID3D11ShaderResourceView> input;
        check(d->CreateShaderResourceView(tex.Get(),&view,input.GetAddressOf()),"video SRV");
        if(processor.dispatch(ctx,input.Get(),pw+1,h,limited)!=nullptr)
            throw std::runtime_error("accepted out-of-bounds active width");
        auto* result=processor.dispatch(ctx,input.Get(),w,h,limited);
        if(!result)throw std::runtime_error("video dispatch failed");
        ComPtr<ID3D11Resource> resource;
        result->GetResource(resource.GetAddressOf());
        desc.Width=w*2;desc.Height=h*2;desc.ArraySize=1;desc.Format=DXGI_FORMAT_R32_FLOAT;
        desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=0;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        check(d->CreateTexture2D(&desc,nullptr,staging.GetAddressOf()),"video test staging");
        ctx->CopyResource(staging.Get(),resource.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped),"video test readback");
        float maxError=0;bool valid=true;
        for(int y=0;y<h*2;y++){
            auto row=reinterpret_cast<const float*>(static_cast<const char*>(mapped.pData)+y*mapped.RowPitch);
            for(int x=0;x<w*2;x++){
                float err=std::abs(row[x]-(off+scale*expected[y*w*2+x]));
                if(!std::isfinite(row[x])||err>0.0002f)valid=false;
                maxError=std::max(maxError,err);
            }
        }
        ctx->Unmap(staging.Get(),0);
        std::printf("Padded %s, %s range, max error %.8f\n",array?"slice 1":"2D",limited?"limited":"full",maxError);
        if(!valid)throw std::runtime_error("video adapter parity failed");
        // Verify resource reuse, not an allocation on every frame.
        if(processor.dispatch(ctx,input.Get(),w,h,limited)!=result)
            throw std::runtime_error("same-size output was not reused");
        testPresentation(d,ctx,result,input.Get(),expected,w,h,pw,ph,array!=0,off,scale);
    }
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
        testVideoAdapter(d.Get(),ctx.Get());
        puts("Padded decoder-view adapter and video range tests passed");
        return 0;
    }catch(const std::exception&){return 1;}
}

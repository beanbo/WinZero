#pragma once
#include "shaders.h"
#include <algorithm>
#include <cmath>
#include <vector>

// Single-owner SDL resources. No windowing or graphics types cross the simulation boundary.
class Renderer {
    struct Instance { float x,y,z,tint; };
    static constexpr Uint32 capacity = 20200*sizeof(Instance);
    SDL_GPUDevice* gpu_ = nullptr;
    SDL_GPUGraphicsPipeline* pipeline_ = nullptr;
    SDL_GPUBuffer* buffer_ = nullptr;
    SDL_GPUTransferBuffer* transfer_ = nullptr;
    std::vector<Instance> near_, far_, markers_;

    SDL_GPUShader* Shader(const Uint8* code,size_t bytes,bool vertex) {
        SDL_GPUShaderCreateInfo info{};
        info.code=code;
        info.code_size=bytes;
        info.entrypoint=vertex ? "vs" : "ps";
        info.format=SDL_GPU_SHADERFORMAT_DXIL;
        info.stage=vertex ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT;
        info.num_uniform_buffers=vertex ? 1 : 0;
        return SDL_CreateGPUShader(gpu_,&info);
    }
public:
    bool Init(SDL_GPUDevice* device,SDL_Window* window) {
        gpu_ = device;
        near_.reserve(20000);
        far_.reserve(20000);
        markers_.reserve(200);
        SDL_GPUVertexBufferDescription desc{0,sizeof(Instance),SDL_GPU_VERTEXINPUTRATE_INSTANCE,0};
        SDL_GPUVertexAttribute attr{0,0,SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4,0};
        SDL_GPUColorTargetDescription surface{};
        surface.format=SDL_GetGPUSwapchainTextureFormat(device,window);
        SDL_GPUGraphicsPipelineCreateInfo p{};
        p.vertex_shader=Shader(vsCode,sizeof(vsCode),true);
        p.fragment_shader=Shader(psCode,sizeof(psCode),false);
        p.vertex_input_state={&desc,1,&attr,1};
        p.primitive_type=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        p.target_info.color_target_descriptions=&surface;
        p.target_info.num_color_targets=1;
        if (p.vertex_shader && p.fragment_shader) pipeline_=SDL_CreateGPUGraphicsPipeline(gpu_,&p);
        if (p.vertex_shader) SDL_ReleaseGPUShader(device,p.vertex_shader);
        if (p.fragment_shader) SDL_ReleaseGPUShader(device,p.fragment_shader);
        SDL_GPUBufferCreateInfo vb{};
        vb.usage=SDL_GPU_BUFFERUSAGE_VERTEX;
        vb.size=capacity;
        buffer_=SDL_CreateGPUBuffer(gpu_,&vb);
        SDL_GPUTransferBufferCreateInfo stage{};
        stage.usage=SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
        stage.size=capacity;
        transfer_=SDL_CreateGPUTransferBuffer(gpu_,&stage);
        return pipeline_ && buffer_ && transfer_;
    }
    void Destroy() {
        if (transfer_) SDL_ReleaseGPUTransferBuffer(gpu_,transfer_);
        if (buffer_) SDL_ReleaseGPUBuffer(gpu_,buffer_);
        if (pipeline_) SDL_ReleaseGPUGraphicsPipeline(gpu_,pipeline_);
    }
    unsigned Labels() const { return (unsigned)markers_.size(); }
    unsigned Visible() const { return (unsigned)(near_.size()+far_.size()); }
    void Prepare(const demo::Simulation& scene,unsigned count,float aspect,float pan) {
        near_.clear(); far_.clear(); markers_.clear();
        const unsigned columns = count==20000 ? 400 : count==5000 ? 200 : 100;
        const auto rows = count/columns;
        float camera=std::sin((float)scene.tick*.005f)*.48f+pan;
        for (unsigned i=0;i<count;++i) {
            float x = ((i%columns+.5f)*5.f/columns-2.5f)-camera;
            if (x< -1 || x>=1) continue;
            float y = (i/columns+.5f)*1.9f/rows-.95f;
            float z = 1.65f+.55f*y;
            float tint=(scene.positions[i%scene.positions.size()]&255)/255.f;
            Instance item{x*aspect*z,y*z,z,tint};
            (z<1.85f ? near_ : far_).push_back(item);
            if (i%113==0) {
                // Both the beacon and its five-digit label use one marker instance.
                item.tint=(float)i;
                markers_.push_back(item);
            }
        }
    }
    bool Draw(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target,float time,float aspect,unsigned count,int height) {
        if (height<=0 || !(aspect>0)) return false;
        auto* mapped=(Instance*)SDL_MapGPUTransferBuffer(gpu_,transfer_,true);
        if (!mapped) return false;
        Uint32 bytes=0;
        for (const auto* batch : {&near_,&far_,&markers_}) {
            if (!batch->empty()) memcpy(mapped+bytes/sizeof(Instance),batch->data(),batch->size()*sizeof(Instance));
            bytes+=(Uint32)(batch->size()*sizeof(Instance));
        }
        SDL_UnmapGPUTransferBuffer(gpu_,transfer_);
        auto copy=SDL_BeginGPUCopyPass(cmd);
        if (!copy) return false;
        SDL_GPUTransferBufferLocation source{transfer_,0};
        SDL_GPUBufferRegion dest{buffer_,0,bytes};
        SDL_UploadToGPUBuffer(copy,&source,&dest,true);
        SDL_EndGPUCopyPass(copy);
        SDL_GPUColorTargetInfo color{};
        color.texture=target;
        color.clear_color={.012f,.026f,.055f,1};
        color.load_op=SDL_GPU_LOADOP_CLEAR;
        color.store_op=SDL_GPU_STOREOP_STORE;
        auto pass=SDL_BeginGPURenderPass(cmd,&color,1,nullptr);
        if (!pass) return false;
        SDL_BindGPUGraphicsPipeline(pass,pipeline_);
        SDL_GPUBufferBinding binding{buffer_,0};
        Uint32 mode=0;
        for (const auto* batch : {&near_,&far_,&markers_}) {
            if (!batch->empty()) {
                float data[]={time,aspect,count==20000 ? .019f : count==5000 ? .038f : .077f,
                              (float)mode,aspect*height,(float)height,0,0};
                SDL_PushGPUVertexUniformData(cmd,0,data,sizeof(data));
                SDL_BindGPUVertexBuffers(pass,0,&binding,1);
                SDL_DrawGPUPrimitives(pass,mode==0 ? 24 : mode==1 ? 3 : 18,(Uint32)batch->size(),0,0);
                binding.offset+=(Uint32)(batch->size()*sizeof(Instance));
            }
            ++mode;
        }
        SDL_EndGPURenderPass(pass);
        return true;
    }
};

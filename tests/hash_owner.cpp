// Observe the order of object destruction without letting a native provider
// access a released caller buffer. Use provider-owned storage for the actual test hash.
#include <windows.h>
#include <bcrypt.h>
#include <cstdlib>
#include <cstdio>
#include <new>
#include <string>

namespace observed {
void* storage;
bool earlyRelease;
int creates,destroys,closes,fault;
void Free(void* p) {
    if (p && p==storage) earlyRelease=true;
    std::free(p);
}
NTSTATUS Create(BCRYPT_ALG_HANDLE alg,BCRYPT_HASH_HANDLE* hash,PUCHAR caller,ULONG,
                PUCHAR secret,ULONG len,ULONG flags) {
    ++creates;
    storage=caller;
    if (fault==1) return -1;
    return BCryptCreateHash(alg,hash,nullptr,0,secret,len,flags);
}
NTSTATUS Update(BCRYPT_HASH_HANDLE hash,PUCHAR bytes,ULONG count,ULONG flags) {
    return fault==2 ? -1 : BCryptHashData(hash,bytes,count,flags);
}
NTSTATUS Finish(BCRYPT_HASH_HANDLE hash,PUCHAR bytes,ULONG count,ULONG flags) {
    return fault==3 ? -1 : BCryptFinishHash(hash,bytes,count,flags);
}
NTSTATUS Destroy(BCRYPT_HASH_HANDLE hash) {
    storage=nullptr;
    ++destroys;
    return BCryptDestroyHash(hash);
}
NTSTATUS Close(BCRYPT_ALG_HANDLE alg,ULONG flags) {
    ++closes;
    return BCryptCloseAlgorithmProvider(alg,flags);
}
}
void* operator new(size_t size) {
    if (auto* p=std::malloc(size?size:1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { observed::Free(p); }
void operator delete(void* p,size_t) noexcept { observed::Free(p); }

#define BCryptCreateHash observed::Create
#define BCryptHashData observed::Update
#define BCryptFinishHash observed::Finish
#define BCryptDestroyHash observed::Destroy
#define BCryptCloseAlgorithmProvider observed::Close
#include "../core/src/base.cpp"

int main() {
    using namespace observed;
    const auto* abc=reinterpret_cast<const uint8_t*>("abc");
    if (wz::Sha256Hex(abc,3)!="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") return 1;
    if (earlyRelease) { std::puts("FAIL caller storage freed before BCryptDestroyHash"); return 2; }
    for (fault=1;fault<=3;++fault) {
        if (!wz::Sha256Hex(abc,3).empty() || !wz::Sha1Raw(abc,3).empty()) return 3;
    }
    std::printf("creates=%d destroys=%d closes=%d early=%d\n",creates,destroys,closes,earlyRelease);
    return earlyRelease || creates!=7 || destroys!=5 || closes!=7;
}

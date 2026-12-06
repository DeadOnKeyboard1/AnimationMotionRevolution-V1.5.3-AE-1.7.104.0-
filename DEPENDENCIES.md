# Dependency provenance for 1.5.5.2

| Component | Exact source used |
| --- | --- |
| CommonLibSSE-NG | [v19.0.0](https://github.com/alandtse/CommonLibSSE-NG/tree/645723cf22c207e648db86b7170429eada48bad6), commit 645723cf22c207e648db86b7170429eada48bad6 |
| commonlib-shared | [def5f6c93db28d20307d8e55a62118fc1c4f0b6c](https://github.com/libxse/commonlib-shared/tree/def5f6c93db28d20307d8e55a62118fc1c4f0b6c) |
| MinHook HDE64 | [v1.3.4](https://github.com/TsudaKageyu/minhook/tree/c3fcafdc10146beb5919319d0683e44e3c30d537), commit c3fcafdc10146beb5919319d0683e44e3c30d537 |
| vcpkg ports and patches | [Registry commit 00c5775211f45cd08b37fce0484b4cb940e422ab](https://github.com/microsoft/vcpkg/tree/00c5775211f45cd08b37fce0484b4cb940e422ab/ports) |

The vcpkg baseline resolves spdlog **1.17.0#1** with Unicode and external fmt support, fmt **12.2.0#1**, Xbyak **7.28**, DirectXMath **2026-06-12**, DirectXTK **2026-05-07#1**, and rapidcsv **8.99**. The pinned portfiles identify upstream source archives and any applied patches. The x64 triplet uses static dependencies and the Microsoft dynamic CRT.

CommonLibSSE-NG is built from source for SE and AE. The build applies the local module discovery overlay in cmake/ModuleDiscovery.inl to the verified CommonLib revision. Offline builds may point SKSE_COMMONLIB_SOURCE_ROOT to a matching checkout and set CMake's FETCHCONTENT_SOURCE_DIR_HDE64 and FETCHCONTENT_SOURCE_DIR_COMMONLIB_SHARED to the exact sources listed above.

AMD FidelityFX SDK 2.4.0 API headers (MIT, see LICENSE.txt), copied unchanged from the SDK's Kits/FidelityFX
(api/include, upscalers/include, framegeneration/include) for [KONGO] T072: AMD FSR 4 Upscaling (native AA) and
FSR Frame Generation in the DirectX 12 presentation path (src/kongo_fsr.cpp).

The signed runtime DLLs (amd_fidelityfx_loader_dx12.dll, amd_fidelityfx_upscaler_dx12.dll,
amd_fidelityfx_framegeneration_dx12.dll, from Kits/FidelityFX/signedbin) are not kept here: the installer copies them
next to the exe from the user's SDK, and the game loads them at run time.

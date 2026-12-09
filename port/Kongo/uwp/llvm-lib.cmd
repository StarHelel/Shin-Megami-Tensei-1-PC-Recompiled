@echo off
rem T075: llvm-lib for the ThinLTO UWP build. The lld that matches clang-cl (msys ucrt64), so it reads its bitcode.
lld-link /lib %*

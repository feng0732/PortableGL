# srgb_probe — sRGB 色彩链路运行时探针

只读实验程序，不修改 PortableGL 库代码。追踪同一张 sRGB 编码 U8 贴图
（字节 187）经过采样、shader、默认帧缓冲、FBO 附件（U8/float）、混合、
mipmap、LINEAR 过滤、Blit、ReadPixels 各阶段的实际数值。

## 构建与运行

```sh
# debug（带错误检查与断言）
gcc -O0 -g -I../.. srgb_probe.c -lm -o srgb_probe_dbg
./srgb_probe_dbg

# release 配置（优化 + NDEBUG + PGL_UNSAFE，验证发布构建行为一致）
gcc -O2 -DNDEBUG -DPGL_UNSAFE -I../.. srgb_probe.c -lm -o srgb_probe_rel
./srgb_probe_rel

# 两种构建输出应逐行相同
diff <(./srgb_probe_dbg) <(./srgb_probe_rel)
```

分析结论见仓库根目录 `srgb-render-path.md`。

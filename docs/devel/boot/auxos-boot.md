# BOOT 内嵌 AuxOS

Windows 目标默认使用产品 BOOT 自带的 AuxOS。构建时 `tools/prepare_product.py` 调用 `tools/package_auxos_boot.py compact_embedded`，把 `vendor/auxos/AuxiliaryOS.img` 的 gzip 内核、cpio initrd、appended DTB 和 cmdline 封装成 `SUNUEFI-AUXv1`，压缩内核后写入 `SUNUEFI-APPv2` 的 AuxOS 区段。

APPv2 同时保存 SimpleInit 和 AuxOS 的长度与 SHA-256。构建期摘要写入 `PianoProductSimpleInitDigest.h`，编译进 ProductCore；运行时先核对 APPv2 和整个 AuxOS 载荷，再核对内核压缩流、initrd 与 DTB，避免使用未固定或损坏的数据。

选择 Windows 且没有安装 ESP AuxOS 覆盖时，ProductCore 在初始化 UFS、显示、输入和 USB owner 之前取得 APPv2 中的 AuxOS：

1. `PianoProductPayloadGetAuxOs` 返回已校验的内嵌载荷；
2. `PianoRawLinuxBootEmbeddedAuxOs` 解压 LZMA 内核到保留内存，复制 initrd 和 DTB；
3. 修订 `/memory/reg`、面板选择和 Gunyah 资源，设置 initrd 与 bootargs；
4. `PianoLateHandoffArmEmbedded` 建立本次 ProductCore 镜像的退出授权；
5. 退出 Boot Services 后直接跳入 AuxOS 内核。

默认路线不需要 ESP 上的 `\EFI\AuxiliaryOS\AuxOsBoot.efi`、`\dtb.dtb` 或 `\cmdline.txt`。AuxOS 使用原 `AuxiliaryOS.img` 内嵌的 DTB 和 cmdline；构建只接受 Android boot v0 格式的 AuxOS 源镜像。

## 安装覆盖版本

引导助手维护页仍提供 **AuxOS 启动应用** 安装入口。用户选择 APK 或 img 后，设备端 `piano-auxos-efi` 生成 `\EFI\AuxiliaryOS\AuxOsBoot.efi` 写入 ESP，并通过 `piano-boot-repack request --auxos installed` 在 BOOT 自有请求页写入“已安装 AuxOS 优先”标记。APK 与 IMG 共用启动模板。APK 的内核自带 initramfs，安装器将内核、空 newc 归档、清理后的实时 DTB 和启动参数一起封装进 EFI，不再依赖 ESP 根目录文件。IMG 保留镜像内的内核、DTB 和原始命令，按 `fastboot boot` 实测的 ABL 运行时参数集合（AVB/vbmeta、verity、hwversion/hwc/hwlevel、dtbo/dtb、boottime、hwid、显示策略、`androidboot.selinux`、`rootwait`、`init`、mtdoops/bootmonitor 等 58 个名字）生成附加参数：同名项优先取当前 Android `/proc/cmdline`，缺失的 `androidboot.*` 查 `ro.boot.*`，再回退到 fastboot 实测值；Android 正常启动自带的内核调优参数不进入 AuxOS。精确重复项会去重。`Cmdline[1536]` 与 `ExtraCmdline[512]` 两个字段共支持 2046 字节，`AuxOsBoot` 会按 1535 字节边界拼接，使 ESP 路径与直接 `fastboot boot` 使用同一组 ABL 启动条件。

下次选择 Windows 时，BootSelect 把该标记传给 ProductCore：标记存在则初始化 UFS 后从 ESP 加载用户安装的 `AuxOsBoot.efi`；标记不存在则使用前述 BOOT 内嵌路线。再次安装 AuxOS 会替换 ESP 文件和该标记；需要恢复内置路线时可用 `piano-boot-repack request --auxos bundled` 清除标记。

ESP 路线需要先启动 UEFI USB 服务供菜单和 Fastboot 使用。最终选择已安装 AuxOS 时，退役流程仍停止 DWC3 端点、释放全部 USB DMA、关闭 USB SMMU，但会在该交接点跳过 `PianoUsbPhyStop()` 并保留 USB 控制器时钟、PHY 时钟和两个 GDSC 电源域，让 AuxOS 内核接手已上电的 PHY。退役账本用独立的 `PIANO_USB_RETIRE_HANDOFF_RETAINED` 证明记录该状态；Android、UEFI 和其他退役路径仍执行完整 PHY 停止与时钟/电源域释放。

更新默认内嵌 AuxOS 时替换 `vendor/auxos/AuxiliaryOS.img`，然后重新执行：

```sh
./build.sh uefi
./build.sh module
```
## 同一镜像的 BOOT 和 ESP 安装包

构建固件时设置 SUNUEFI_AUXOS_IMAGE 指向 Android boot v0 镜像的绝对路径。随后给 bash build.sh module 增加 --auxos-variants 和同一镜像路径。打包器核对 APPv2 中的源镜像摘要后输出两个带后缀的 ZIP。内核自带 initramfs 时支持零长度外部 ramdisk，并保留该镜像的原始启动参数。

通过 Android 模块管理器安装一个版本，确认安装或更新引导，重启选择 Windows。BOOT 版切回内嵌镜像，不删除 ESP 文件。ESP 版保留同一内嵌核心，自动转换随包镜像，校验并替换 ESP 的 AuxOsBoot.efi 后设置优先标记。测试期间不要再用维护页导入 APK，否则会替换对照镜像。

# AuxOS 单 EFI 启动

Windows 路线不内嵌 AuxOS。产品 BOOT 的 APP 载荷只包含 SimpleInit；选择 `WINDOWS` 后，固件从 ESP 加载用户安装的 `\EFI\AuxiliaryOS\AuxOsBoot.efi`。如果 ESP 上不存在该文件，或有两块 ESP 都带有该文件，启动停在错误页，不会回退到其他镜像。

固件先在初始化 UFS 并发布产品存储卷后查找 ESP，`FindEspHandle` 要求唯一一块 ESP 能打开 `\EFI\AuxiliaryOS\AuxOsBoot.efi`。启动流程确认窗口结束后，`ProductCore` 再次刷新 ESP 句柄，用 `PianoApplicationRunFile` 加载并启动该应用。

## 安装

引导助手的启动页提供 Android、UEFI、Windows 三条路线。选择 Windows 并保存前，助手会检查 ESP 上是否存在 `\EFI\AuxiliaryOS\AuxOsBoot.efi`；不存在时提示先在维护页安装 AuxOS。

用户在维护页的 **AuxOS 启动应用** 选择本地 AuxOS APK 或 Android boot v0 `auxos.img`，设备端 `android/native/piano-auxos-efi.c` 按输入格式生成单个 `\EFI\AuxiliaryOS\AuxOsBoot.efi` 写入 ESP。输入不随产品和仓库分发；`tools/build_auxos_efi.py` 是同一转换的 PC 版本。设备端按存储页镜像选择相同的范围查找所选文件：本地共享存储根目录、最多 32 层、不跟随目录符号链接，同名同大小的文件必须唯一。

APK 路径读取 `assets/asset-manifest.txt`、`assets/builtin/kernel.zst`，校验 SHA-256 并解压得到 `assets/builtin/kernel`，确认它是 PE32+ AArch64 UEFI application。安装器读取当前 Android 的实时设备树 `/sys/firmware/fdt`，校验 FDT magic、`totalsize` 与文件大小，禁用 `/chosen` 中上一轮 Android 遗留的 `linux,initrd-start/end`、`bootargs`、`kaslr-seed`、`rng-seed` 等属性，再按当前 Android 启动条件生成运行时 cmdline。内核、124 字节 newc trailer、清理后的实时 DTB 和 cmdline 一起封装成 `SUNUEFI-AUXv1` 载荷，追加到 `AuxOsBootTemplate.efi` 的 PE 节并写回 ESP。

`img` 路径按 Android boot v0 page 2048 读取 gzip 内核、cpio initrd（允许零长度外部 ramdisk）、appended DTB 和镜像自身 cmdline。安装器按 `fastboot boot` 实测的 ABL 运行时参数集合生成附加参数，包括 AVB/vbmeta、verity、hwversion/hwc/hwlevel、dtbo/dtb、boottime、hwid、显示策略、`androidboot.selinux`、`rootwait`、`init`、mtdoops/bootmonitor 等 58 个名字：同名项优先取当前 Android `/proc/cmdline`，缺失的 `androidboot.*` 查 `ro.boot.*`，再回退到 fastboot 实测值；`debug_ext.initrd_size=0` 固定写入，Android 正常启动自带的内核调优参数不进入 AuxOS。精确重复项会去重。`Cmdline[1536]` 与 `ExtraCmdline[512]` 两个字段共支持 2046 字节，`AuxOsBoot` 会按 1535 字节边界拼接。带外部 ramdisk 的镜像在生成载荷时移除原有的 `panic=`、`reboot_timeout=` 自动重启选项并追加 `panic=0 reboot_timeout=0`；使用内核内嵌 initramfs、ramdisk 长度为 0 的镜像保留镜像 cmdline 并合并附加参数。PC 端转换 APK 时输出其自带的 UEFI 内核 PE；boot v0 镜像输出带 `SUNUEFI-AUXv1` 载荷的单文件 EFI。

PC 端需要先用 `./build.sh uefi` 生成空模板：

```sh
python3 tools/build_auxos_efi.py AuxOS-release.apk \
  -o AuxOsBoot.efi --template artifacts/product/AuxOsBootTemplate.efi
```

产品构建只生成空的 `AuxOsBootTemplate.efi`；`./build.sh esp` 不预置带镜像的 `AuxOsBoot.efi`，构建也不读取或内嵌 `AuxiliaryOS.img`。

## 启动

1. 早期选择器（BootSelect）读取持久请求，把目标 4（Windows）交给 `ProductCore`。
2. `ProductCore` 初始化 UFS、发布 FAT 卷并找到带 `\EFI\AuxiliaryOS\AuxOsBoot.efi` 的唯一 ESP；如果应用缺失或重复，停在错误页。
3. `AuxOsBoot` 扫描自身 PE 映像末尾的 `SUNUEFI-AUXv1` 载荷，校验魔数、长度、各段 SHA-256；把内核复制到保留的 Kernel 窗口，展开 DTB 到保留区，修订 `/memory/reg`，按当前启动面板和 Gunyah 资源快照选择面板并重建 `/hypervisor/qcom,resource-manager-rpc@*` 节点（补齐 ABL 同款 `qcom,free-irq-start`、`qcom,is-full-duplex`、`qcom,rx/tx-message-size`、`qcom,rx/tx-queue-depth` 属性）。
4. `AuxOsBoot` 清理 `/chosen` 中 radix/EFI 交接遗留属性，写入 `bootargs`、`linux,initrd-start/end`（外部 ramdisk 存在时），然后调用 `PianoProductExitBootServicesResult` 退出 Boot Services。退出时 `ProductCore` 的 owner 账本停止 UFS、USB、输入和显示；Windows/AuxOS 交接收尾保留 USB 控制器 PHY 时钟和 GDSC 电源域，供 AuxOS 内核接手，账本记录为 `PIANO_USB_RETIRE_HANDOFF_RETAINED`。
5. 退出服务后 `AuxOsBoot` 恢复 UFS、SDHCI、MDSS、USB、QCE 五个 SID 的 SMMU bypass 映射（`PianoAuxRestoreStreams`），清除缓存并跳入 AuxOS 内核。

应用缺失、载荷头无效或 SHA 不匹配时停在错误页，不会回退到其他镜像。

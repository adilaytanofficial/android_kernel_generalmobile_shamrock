# Contributing — GM 5 Plus (shamrock) Linux 7.1.3 for Android 17

This is the kernel of the GM 5 Plus (`shamrock`, MSM8952) Android 17 / mainline port.
The full guide (setup, build, flash, measuring, known pitfalls, open tasks, PR rules) lives in
the device repo, in Turkish:

https://github.com/bukkitcraft/android_device_generalmobile_shamrock/blob/lineage-24.0/CONTRIBUTING.md

Short version:

- Branch off `lineage-24.0-dec`, one change per PR.
- Config: `arch/arm64/configs/shamrock_a17_defconfig`. Build with
  `scripts/build_kernel.sh` from the device repo (GCC aarch64).
- Commit subjects use the usual kernel prefixes: `drm/msm/mdp5: ...`,
  `arm64: dts: msm8952-shamrock: ...`.
- Say what you tested on the phone. After any IOMMU / remoteproc change, watch the modem
  for at least 5 minutes (a 2M IOMMU page change once broke IPA and crashed the modem).

The tree is based on the msm8916-mainline / msm8953-mainline community kernels; credit to
their authors. Generally useful fixes should go upstream through the kernel mailing lists.

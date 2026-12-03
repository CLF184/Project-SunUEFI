# Embedded AuxOS source

`AuxiliaryOS.img` is the original Piano AuxiliaryOS Android boot v0 image.
The product build parses its gzip kernel, raw CPIO initrd and appended DTB,
compresses the kernel with the fixed EDK2 `LzmaCompress`, and writes the
result directly into the APPv2 payload.

No pre-split or pre-compressed AuxOS payload is stored in the repository.
Replace this image to update AuxOS, then rebuild the product and Android
module.

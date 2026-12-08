# OpenBIOS for Highly Experimental (PSF1 only)

```sh
git clone https://github.com/pcsx-redux/pcsx-redux.git
cd pcsx-redux
git submodule update --init
cd src/mips
git apply openbios-he.patch
cd openbios
make HE_PREBOOT=true BOOT_MODE=fast OPENBIOS_SHELL=shell # mipsel-none-elf-gcc in the PATH
python3 he-preboot.py openbios.elf openbios.bin openbios-he.bin
```

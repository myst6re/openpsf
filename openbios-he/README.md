# OpenBIOS for Highly Experimental (PSF1 only)

```sh
git clone https://github.com/pcsx-redux/nugget.git
cd nugget
git checkout c14ec5c
git apply openbios-he.patch
cd openbios
make HE_PREBOOT=true BOOT_MODE=fast OPENBIOS_SHELL=shell # mipsel-none-elf-gcc in the PATH
python3 he-preboot.py openbios.elf openbios.bin openbios-he.bin
```

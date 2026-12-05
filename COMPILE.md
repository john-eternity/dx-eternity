## Building from Source (Windows 64-bit)

**Eternity** is maintained as a `Source/` overlay on top of upstream **DevilutionX 1.5.4**.

> **Note on Closed Realm:** Open-source builds must pass `-DDX_USE_GUARD_STUB=ON`. Community builds have full **Single Player** and **LAN / TCP / ZeroTier** support, while official **Closed Realm** servers require the signed official release binary.

### 1. Prepare the Source Tree

Clone upstream DevilutionX `1.5.4`, overlay this repository's `Source/` directory, and fetch the two single-header `stb` libraries (`stb_image.h`, `stb_truetype.h`):

```bash
# Clone upstream DevilutionX 1.5.4
git clone --depth 1 --branch 1.5.4 https://github.com/diasurgical/devilutionX.git
cd devilutionX

# Overlay DX:Eternity Source/ (replace <path-to-dx-eternity> with your local clone)
cp -rf <path-to-dx-eternity>/Source/* ./Source/

# Fetch required stb headers
mkdir -p 3rdParty/stb
curl -fsSL https://raw.githubusercontent.com/nothings/stb/master/stb_image.h -o 3rdParty/stb/stb_image.h
curl -fsSL https://raw.githubusercontent.com/nothings/stb/master/stb_truetype.h -o 3rdParty/stb/stb_truetype.h

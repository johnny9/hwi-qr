# hwi-qr

> [!WARNING]
> **Proof of concept. Do not use this software with real funds.**
>
> `hwi-qr` is experimental, has not been independently audited, and has not
> completed physical-device interoperability or release testing. Its interfaces,
> stored profile format, and security model may change without notice.

`hwi-qr` explores using an air-gapped QR signer as a Bitcoin Core external
signer without modifying Bitcoin Core. It implements the small subset of the
[HWI](https://github.com/bitcoin-core/HWI) command-line interface needed to:

1. enroll a public wallet account from an animated BC-UR `crypto-account` QR;
2. return receive and change descriptors to Bitcoin Core; and
3. exchange an unsigned and signed PSBT using animated BC-UR `crypto-psbt` QRs.

The program never needs the seed or private keys. Signing remains on the
air-gapped device.

## Project status

This repository is a research prototype, not a supported wallet integration or
release candidate.

| Area | Status |
| --- | --- |
| HWI-style `enumerate`, `getdescriptors`, and `signtx` commands | Implemented |
| Native SegWit singlesig account 0 | Implemented |
| BC-UR `crypto-account` and `crypto-psbt` transport | Implemented |
| Unit tests for account, descriptor, UR, profile, and PSBT validation | Passing locally |
| Synthetic camera-to-HWI end-to-end test on Fedora | Passing locally |
| Physical Jade interoperability | Not yet validated end to end |
| Physical SeedSigner interoperability | Not yet validated end to end |
| Real-funds use or independent security review | **Not performed** |
| macOS, Windows, and reproducible release packaging | Not yet validated |

The synthetic camera test exercises Qt Multimedia, FFmpeg, V4L2, ZXing,
BC-UR reassembly, account parsing, profile creation, and HWI JSON output. It
does not substitute for testing real hardware, real camera conditions, or the
complete Bitcoin Core wallet flow.

## Supported scope

The current prototype intentionally accepts only:

- native SegWit singlesig;
- account 0 at `m/84'/coin_type'/0'`;
- Bitcoin mainnet and Bitcoin test-family networks;
- PSBTv0;
- animated BC-UR `crypto-account` enrollment; and
- animated BC-UR `crypto-psbt` signing requests and responses.

For SeedSigner, select its animated/default xpub export. For Jade, select
**Options → Wallet → Export Xpub**, then **Native Segwit**, **Singlesig**, and
**Account Index 0**.

Static text xpubs, output descriptors, SeedQRs, Coldcard QR formats, multisig,
Taproot, other account paths, and other animated QR protocols are not supported.
`displayaddress` is deliberately unsupported because displaying an address on
the host does not provide hardware-wallet verification.

## How it works

1. Bitcoin Core calls `hwi-qr enumerate`. On first use, a window asks for the
   signer's `crypto-account` QR.
2. `hwi-qr` validates the account policy and saves a limited local enrollment
   profile.
3. `getdescriptors --account 0` validates the same account export and returns
   checksummed receive and change descriptors.
4. `signtx` validates Bitcoin Core's PSBT and displays it as an animated
   `crypto-psbt` QR.
5. After signing on the air-gapped device, `hwi-qr` scans the returned
   `crypto-psbt`. It accepts the response only if it preserves the unsigned
   transaction and original PSBT metadata, retains the enrolled fingerprint,
   and adds only recognized signature or finalization fields.

Cancelling the first enrollment scan makes `enumerate` return `[]`, the normal
HWI representation for no available signer.

## Enrollment data and privacy

The durable profile contains only the lowercase master fingerprint, network,
display model, and a SHA-256 commitment to the normalized account record. It
does **not** store the xpub or either descriptor.

To bridge Bitcoin Core's immediate `enumerate` and `getdescriptors` calls, the
full account CBOR is written to the per-user runtime directory with mode
`0600`. It is consumed once and expires after ten minutes. A later descriptor
request therefore asks the user to scan the account QR again. Run `hwi-qr
profile forget` to remove the durable enrollment.

An xpub is not a spending key, but it is privacy-sensitive: anyone who obtains
it can derive the account's addresses and observe its transaction history. The
fingerprint is only a routing identifier, not a collision-resistant identity;
the account commitment detects a different xpub presented under the same
fingerprint.

## Build

Requirements:

- C++20 and CMake 3.22+
- Qt 6.5+: Core, Concurrent, Multimedia, Test, and Widgets
- [zxing-cpp](https://github.com/zxing-cpp/zxing-cpp) for camera QR decoding
- [Blockchain Commons bc-ur](https://github.com/BlockchainCommons/bc-ur) for
  UR and fountain coding
- libqrencode for QR rendering

The canonical source pins and SHA-256 digests are recorded in
`cmake/Dependencies.cmake`. The bc-ur build must carry
`packaging/bc-ur-bound-fountain-decoder.patch`, which bounds
attacker-controlled fountain metadata before allocation.

The QR-enabled Bitcoin depends build contains the required static libraries:

```sh
cmake -S . -B build -G Ninja \
  -DCMAKE_PREFIX_PATH=/absolute/path/to/bitcoin/depends/x86_64-pc-linux-gnu \
  -DHWI_QR_BUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

System packages can be used when they provide the same Qt, zxing-cpp, bc-ur,
and qrencode development files. Do not use an unpatched bc-ur build for
untrusted camera input.

FFmpeg is not used to encode transactions or QR data. It is Qt Multimedia's
Linux camera backend: frames pass through Qt/FFmpeg and are decoded by
zxing-cpp.

## Try it with Bitcoin Core

Point Bitcoin Core at the absolute executable path:

```ini
signer=/absolute/path/to/hwi-qr/build/hwi-qr
```

On a Bitcoin Core build that enforces signed bundled-sidecar policy for custom
signers, opt into the normal external-signer policy:

```ini
signerpolicy=any
```

Start Bitcoin Core from the graphical desktop session so the signer process can
access the display and camera. Then create an external-signer wallet in the Qt
GUI; the enrollment scanner appears during device enumeration.

Useful direct checks:

```sh
hwi-qr profile status
hwi-qr enumerate
hwi-qr --fingerprint deadbeef --chain test getdescriptors --account 0
printf '%s' 'signtx BASE64_PSBT' | hwi-qr --stdin --fingerprint deadbeef --chain test
hwi-qr profile forget
```

All machine-readable responses go to stdout as one JSON value. Diagnostics go
to stderr.

## Camera end-to-end test

The optional Linux camera test sends a synthetic, non-secret `crypto-account`
QR through a V4L2 loopback camera and requires `hwi-qr enumerate` to return the
fixture fingerprint `deadbeef`.

On Fedora, install and load `akmod-v4l2loopback`, build with
`HWI_QR_BUILD_TESTS=ON`, then run:

```sh
tests/camera_e2e.sh build
```

The default test camera is `/dev/video0`; override it with
`HWI_QR_TEST_CAMERA`. Test profile and runtime data stay under `.tmp` and are
removed afterward, so the enrolled signer profile is not changed.

## AppImage experiment

After building, install `linuxdeploy` and run:

```sh
packaging/build-appimage.sh build
```

The script creates a fresh AppDir, installs the binary and metadata, bundles
its non-system shared libraries, and asks linuxdeploy to produce an AppImage.
The resulting artifact is experimental and is not a signed or supported
release.

## License

MIT. See [`LICENSE`](LICENSE).

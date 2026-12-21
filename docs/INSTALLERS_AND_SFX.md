# Installers and self-extracting archives

XFileUnpacker can list, test, and extract supported payloads from installers,
self-extracting archives (SFX), and bundled applications. These operations read
the package without running its installer, launcher, or scripts. Coverage
depends on the container variant and compression methods.

[Python bundles](#python-bundles) · [Installers](#installers) · [Self-extracting archives](#self-extracting-archives) · [Commands](#commands)

## Python bundles

| Format | Typical input | What XFileUnpacker extracts | Scope |
| --- | --- | --- | --- |
| **Nuitka onefile** | Windows `.exe` | Compiled native program, DLLs, and bundled data | Nuitka 4.4 table-of-contents payloads and older Zstandard-compressed `KAY` streams. Zstandard payloads have a 256 MiB decoded limit. A standalone distribution carries its dependencies alongside the executable. |
| **PyInstaller CArchive** | Launcher such as `app.exe` | Embedded script records, data, libraries, and nested archives such as `PYZ.pyz` | Extracts the records stored in the CArchive. Files distributed alongside a one-directory launcher are already separate. |
| **PyInstaller PYZ** | `.pyz` member | Python module bytecode from supported PYZ entries | Open the extracted PYZ separately. |
| **py2exe** | Windows `.exe` with a `PYTHONSCRIPT` resource | `0000-entry-scripts.pyc.marshal` and, when appended, `0001-payload.zip` | The marshal member includes the entry script and startup code. Open a separately distributed `library.zip` as a ZIP archive. |

Python script records and modules may be stored as bytecode or marshalled
code objects. Extraction does not reconstruct Python source.

## Installers

| Family | Typical input | What XFileUnpacker extracts |
| --- | --- | --- |
| **Inno Setup** | `setup.exe` | Installation files from supported layouts with embedded data. External data and encrypted variants are outside this reader's documented coverage. |
| **NSIS** | `setup.exe` | Files from supported stored, zlib, NSIS BZip2, and LZMA layouts, including supported solid archives. |
| **InstallShield** | `setup.exe`, `setup.boot`, `.cab`, `.z` | Files or embedded components from supported families such as InstallShield 3/5, 7 All-in-One, Developer 7, 12–2012 Setup, and ISSetupStream. The reader and output depend on the layout. |
| **Advanced Installer bootstrapper** | `setup.exe` | Embedded packages and bootstrapper data. Open extracted archives such as `FILES.7z` separately. |
| **Smart Install Maker** | `setup.exe` | Embedded cabinet components, including supported empty and multipart cabinets. |
| **Makeself** | `.run`, shell script | Embedded TAR or compressed TAR payloads in supported shell wrapper layouts. |

## Self-extracting archives

| Family | Typical input | What XFileUnpacker extracts |
| --- | --- | --- |
| **ZIP SFX** | `.exe` with an embedded ZIP archive | ZIP members. A PE carrier can expose the `PE_ZIPSFX` unpack handle. ZIP method and password support apply to the payload. |
| **7-Zip SFX** | `.exe` with an embedded 7z archive | 7z members from recognized wrappers. The build reports partial native reading support. |
| **FreeArc SFX** | XFileUnpacker-generated `.exe` | The FreeArc payload located through the XFileUnpacker stub's overlay locator. For creation and supported options, see [FreeArc writer](FREEARC_WRITER.md#windows-self-extracting-output). |
| **Active Delivery (SFX AD01)** | `.exe` | Delivered files and verified embedded password metadata for supported packages. |
| **INFTool** | `.exe` | Embedded CAB components or supported legacy ZIP local records. Encrypted ZIP members require a password. |
| **PackageForTheWeb** | `.exe` | Decoded settings and validated embedded CAB components. |

## Commands

Use automatic reader selection first. These commands work with a supported
installer, SFX, or Python bundle:

```text
xfu l app.exe
xfu t app.exe --verbose
xfu x app.exe -oextracted
```

A self-extractor or wrapper that holds exactly one archive (Makeself, RPM, ZIE,
Panorama, Atari and DOS self-extractors and similar) is read down to that
archive, so its files are listed and extracted directly. Select the wrapper's
own type or reader (`--reader "sfx arc"`) to get the archive itself, named like
`0000-payload.arc`. A package with several inner archives, such as SFX ARCV2 or
SoftPaq 4, still lists them as members.

A ZIP self-extractor that is cut (a download that stopped) gives the members
ahead of the cut, with exit code `1`.

If extraction produces another archive, open it separately. For example,
for a PyInstaller payload with the member name `PYZ.pyz`:

```text
xfu l extracted/PYZ.pyz
xfu x extracted/PYZ.pyz -omodules
```

See the [supported formats catalog](CURRENT.md) for more families and
[archive formats](ARCHIVE_FORMATS.md) for reader selection and stream limits.

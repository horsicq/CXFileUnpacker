# Archive formats and stream filters

Use the commands below to see what your XFileUnpacker build supports.

| Command | What it shows |
| --- | --- |
| `xfu --capabilities` | Available readers, writers, and stream filters |
| `xfu --formats` | Recognized file types, including inspection-only formats |

[Reading](#reading) · [Executable payloads](#executable-payloads) · [Writing](#writing) · [Verification](#verification)

## Reading

```text
xfu l archive.tar
xfu t archive.zip --reader native --verbose
xfu x image.iso -ooutput
xfu x input.bin --reader native:raw -ooutput
```

Listing, testing, and extraction use the same reader selection.

| Reader | Behavior |
| --- | --- |
| Automatic, or `--reader native` | Detects the input and opens the corresponding in-process reader. |
| `--reader native:<format>` | Selects a reader such as `native:tar` or `native:zip` and validates the input against that format. |
| `--reader native:raw` | Opens an ordinary file as one member. Recognized compressed streams use the native decoder. |
| `--reader native:empty` | Opens a zero-byte archive with no members. |

The legacy CPIO options `--options=cpio:hdrcharset=CP437` and
`--options=cpio:pwb=1` enable CP437 filenames and PWB binary modes,
respectively.

Nintendo Switch XCI images expose entries under their cartridge partition names.
PFS0 and HFS0 listings use the names stored in the container. NRO files expose
program segments and ASET assets. PlayStation firmware packages and plaintext
PS4 and PS5 PKG primary file tables can be listed, tested, and extracted. See the
[7-Zip plugin comparison](../../_mylibs/xxfclib/docs/7ZIP_PLUGIN_COMPATIBILITY.md)
for the supported variants.

Unity SerializedFile extraction emits DDS for supported little-endian Texture2D objects and
OBJ for supported triangle meshes. DDS retains the mip chain. OBJ includes
available normals, UVs, and submesh groups. A MeshFilter can export its local
mesh. The reader also exports supported Font and AudioClip objects as TTF or
OTF and FSB5, respectively, and extracts the byte payload of TextAsset objects.
Streamed textures and meshes can use their matching `.resS` file. Streamed audio
can use its matching `.resource` file. Other objects are extracted as raw bytes.

For supported encrypted Unreal PAK files, supply the existing 64-digit
hexadecimal AES-256 key through the archive password control. Hosted builds
configured with `XXFC_OODLE=ON` can decode supported Oodle blocks in process.
That build option requires a matching Rust 1.88+ toolchain at build time.

### Compressed and encoded layers

Automatic reading unwraps nested compression, Base64, and uuencode. For a
compressed stream, the reader inspects the first 4 MiB of decoded data for an
inner archive. Evenly distributed data, such as compressed or encrypted
bytes, is streamed as one member without a temporary copy. Text is decoded
in full so structured readers such as FASTA, SAM, and Wavefront OBJ can
validate every line.

| Limit | Behavior |
| --- | --- |
| 4 MiB decoded | Layers and envelope payloads up to this size are decoded in memory. Larger inner archives can use a temporary copy during listing and extraction. |
| 8 layers, 4 GiB decoded per layer | Bounds for nested decoding. |
| 1 GiB decoded for Zstandard and LZ4 streams | The stream reader reports larger inputs as too large to open. |

A layer that exceeds the inner-archive limit or the memory available to
`xfu t` can still open as one member. Listing and extraction also fall
back to a single member with a diagnostic when temporary storage is
unavailable.

### Base64 and uuencode envelopes

- Recognition requires a first line of the form `begin <octal mode> <name>`
  or `begin-base64 <octal mode> <name>`, with one to six octal digits.
  Each envelope or block becomes one member. Member names are kept up to
  255 bytes.
- A Base64 header can be up to 4,096 bytes long. The closing `====` line
  permits trailing spaces or tabs. A later malformed `begin-base64`
  header appears as a failed member.
- An envelope missing `====` can still decode as incomplete (exit code
  `1`) when only blank lines separate the payload from the next envelope,
  NUL or `0x1A` padding, or end of file. Other intervening text causes
  failure, even beyond the first 64 KiB. This includes a line using the
  Base64 alphabet after the final short data line. A first envelope whose
  name can be used directly as a member name requires `====`.
- A later uuencoded block whose zero-length and `end` lines are missing
  appears as a failed member if other text follows its data.

### Links, checksums, and incomplete archives

| Input | Behavior |
| --- | --- |
| TAR and XAR hard links | Extraction copies the target file's data, following chains of hard links. TAR resolves a member path and XAR resolves a member ID. A target that is a symbolic link, folder, or special file produces an empty placeholder. A missing target fails both testing and extraction. |
| TAR symbolic links | Extraction creates a symbolic link for a relative target inside the output folder. If the target points outside or the operating system denies creation, extraction reports the member and target. Testing leaves the target untouched. |
| CPIO and mtree symbolic links | Extraction produces an empty placeholder and testing leaves the target untouched. |
| CPIO with CRC (`070702`) | Uses the newc layout. Testing and extraction check each member's checksum. |
| ISO 9660 | A name such as `README.;1` appears as `README`. Rock Ridge names are used when every member has one, otherwise the Joliet names, otherwise the names of the primary volume, which are 8.3 names on many discs. With Joliet names, a file that only the primary volume lists follows at the end. If one of the two trees is damaged, the other is read. Files with impossible sizes, which some copy protections put on a disc, are listed; testing and extraction report them as failed and read the others. |
| ZIP with a prefix | Opens from its end records. This covers script and self-extractor prefixes. Listing, testing, and extraction report an incomplete archive when the central directory has fewer entries than the end record declares. |

## Executable payloads

See [installers and SFX](INSTALLERS_AND_SFX.md) for PyInstaller and other
executable wrappers.

### py2exe launchers

```text
xfu l app.exe
xfu x app.exe -ooutput
xfu x output/0001-payload.zip --reader native:zip -omodules
```

The reader identifies launchers through their `PYTHONSCRIPT` PE resource
and exports `0000-entry-scripts.pyc.marshal`. This member contains the original
marshalled code objects, including the application entry script and py2exe
startup code. Extraction copies the bytecode as-is.

The last command applies when the launcher has an appended library and
extraction produces `0001-payload.zip`. For distributions with a separate
`library.zip`, open that file directly. Paths stored in the PE resource
are informational.

### Nuitka onefile

```text
xfu l app.exe
xfu t app.exe
xfu x app.exe -ooutput
```

The `nuitka_onefile` reader recovers the native program, DLLs, and bundled
data from a Windows onefile launcher. It supports the Nuitka 4.4
table-of-contents layout and older Zstandard-compressed `KAY` streams,
including payloads stored inside the PE or appended after it. Zstandard
payloads have a 256 MiB decoded size limit.

A Nuitka standalone distribution already exposes its files in the
distribution directory. Executable payload extraction reads the input
without launching it.

## Writing

`--format=<name>` selects the container or wire variant. `--filter=<name>`
wraps its output in a compressed or encoded stream when that combination is
supported. The output suffix is used when no format is specified. For raw
streams, provide exactly one regular input file.

```text
xfu a backup.tar alpha.txt beta.txt
xfu a backup.tar.gz alpha.txt beta.txt --format=pax --filter=gzip
xfu a archive.zip alpha.txt --compression=deflate
xfu a data.gz alpha.txt --format=raw --filter=gzip
```

### Selecting a writer

Compression methods and levels depend on the chosen format or filter;
unsupported combinations return an error. Use `xfu --capabilities` to see
which named formats and filters are compiled into the current build.
The same input rules apply whether you select a general-purpose writer by
suffix or with `--format`, `--filter`, or `--options`. For example, `.tgz`,
`.tbz2`, and `.txz` select compressed TAR. `.zip`, `.cpio`, `.7z`,
`.wim`, `.pax`, `.iso`, `.xar`, `.mtree`, `.nsp`, `.pfs0`, and `.nro` select their corresponding
writers.

The NSP/PFS0 writer stores files in a flat container with unique leaf names.
`--format=pyinstaller` writes a stand-alone data CArchive, typically with the
`.pkg` suffix. Its input folders are traversed and relative file paths are
preserved. The output is a package for a PyInstaller bootloader or archive
reader.

The NRO writer accepts a linked AArch64 libnx ELF or the three extracted program
segments `text.bin`, `rodata.bin`, and `data.bin`. Add `icon.jpg`, `control.nacp`,
and either `romfs.bin` or a `romfs` directory to include the corresponding assets.

```text
xfu a homebrew.nro program.elf icon.jpg control.nacp romfs
xfu a updated.exe original.exe assets --format=pyinstaller-exe
```

The PyInstaller executable repacker accepts an unsigned Windows PyInstaller
2.1+ executable as its first input. It preserves the bootloader and unchanged
packed entries. It replaces or adds ordinary data as type `x`. It can add
`.pyc` scripts that match the bundled Python bytecode version, and `.dll` or
`.pyd` files that match the bootloader architecture. Existing scripts and
binaries are preserved, including data stored under type `b`.

`--format=ps3iso` writes a plain disc image with PS3 system-area metadata.
Pass the `PS3_GAME` directory or one enclosing folder. The image root contains
`PS3_GAME`, and the writer derives the title ID from `PS3_GAME/PARAM.SFO`. It
creates a Joliet tree alongside ISO 9660 and supports large files and `.66600`,
`.66601`, … split inputs. Names must be representable as primary ISO 9660 level
2 names.

PEA, [FreeArc](FREEARC_WRITER.md), and [numbered split volumes](SPLIT_FORMAT.md)
use separate writers. These take regular files only. They give new archives
default permissions, replace a destination symlink with the archive, and
refuse a destination below a linked folder. Split creation also refuses an
existing volume series. See [specialized formats](SPECIALIZED_FORMATS.md)
for those writers' limits.

### Output staging and replacement

General-purpose writers first check the output path. A directory, an
overlong filename, or an existing archive the account cannot write is refused
with `<archive>: cannot create the archive: <reason>`.

1. The writer validates the input tree and opens a sibling staging file
   exclusively. The staging name follows `.xfu-<8 hex digits>-<n>.tmp`.
2. It checks every write. A refused input, write failure, or cancellation
   leaves an existing archive in place.
3. It verifies the staging file's identity before publishing the result.
   If another process replaces the staging file, publication fails.

When the destination was absent, the writer publishes without replacing a
file that appeared meanwhile. It uses a hard link followed by staging cleanup
on supported POSIX filesystems, or a move without replacement on Windows.
The POSIX rename fallback checks the destination before renaming and leaves
a short race window on filesystems without hard links.

| Destination | Behavior |
| --- | --- |
| Writable archive in a directory that disallows new files | Builds the archive in a temporary file and then copies it over the existing file in place, preserving its permissions, owner, and hard links. A failed final copy can leave an incomplete archive and reports the failure. |
| Seekable device such as `/dev/null` | Writes directly. |
| FIFO or other non-seekable stream | Finishes the archive before writing it to the stream. |
| Standard output, including `/dev/stdout` aliases | Sends archive bytes to stdout and member lines and the summary to stderr. |

### Interrupted operations

A killed or interrupted process can leave a staging file behind.
Directory traversal skips staging artifacts from creation and extraction,
including xxfclib's `.xxfclib.tmp.<n>` files for ZIP, RAR, ISO 9660, and uImage
and its `.xxfclib.tmp.<32 hex digits>` files for 7z. Explicitly naming a
staging file as an input stores it.

### Permissions and destination links

Replacing an archive preserves its permissions. On POSIX systems, it also
preserves owner and group when the account can set them. Other hard links to
the original archive continue to refer to the old contents.

On POSIX systems, an output symlink selects the target archive and survives
its replacement. In a world-writable sticky directory such as `/tmp`, the
symlink must belong to the current user or to the directory's owner. On
Windows, name the target archive directly. Missing destination directories
are created, and existing directories can be reached through links.

### Input files, folders, and links

| Input | Behavior |
| --- | --- |
| Directory for TAR, ZIP, 7-Zip, CPIO, WIM, ISO 9660, XAR, or mtree | Recurses in name order and includes empty directories. |
| Directory for ar, shar, or WARC | The writer requires individual files. |
| Directory for a single-file stream such as GZIP, BZIP2, or XZ | The writer requires exactly one regular file. Use a compressed TAR for a directory. |
| Symbolic link named on the command line | Stores its file or directory target under the link's name. |
| Symbolic link discovered during recursion, a device, or another special file | The writer refuses the input. |

The writer checks that files and directories still match what it found during
traversal. POSIX builds check device and inode and avoid following a link
discovered during traversal. A replaced input can produce
`source changed or cannot be read`. Windows treats symbolic links and
junctions as links. Other reparse points, such as cloud placeholders and
deduplicated files, are handled as ordinary files or directories.

An input discovered more than once is stored once. Different inputs with
the same member name are refused. The ar writer stores basenames, so
`a/x` and `b/x` both appear as `x`. XFileUnpacker extraction keeps both.

Successful creation lists each member, then reports the file count, the
folder count when applicable, and the format. A refused input reports the
path and reason, such as a missing file, insufficient permissions, or a
value the selected format cannot store.

### Member metadata

| Writer | Metadata |
| --- | --- |
| TAR, CPIO, ar, mtree | POSIX modes, times, owner, and group |
| ZIP | DOS date and time, with Unix mode on POSIX |
| 7-Zip | Windows attributes and FILETIME, with Unix mode on POSIX |
| XAR | Mode, owner, group, and member time. The table of contents carries creation time and SHA-1. |
| ISO 9660 | Time only |
| WIM | No permissions or timestamp metadata |

PAX headers preserve timestamps before 1970. Writers with a limited date
range store the nearest representable time and report the adjustment after
creation.

| Writer or header | Supported years |
| --- | --- |
| ustar headers, including suffix-selected TAR, `ustar`, `gnutar`, and `v7tar` | 1970–2242 |
| CPIO | 1970–2106, or through 2242 for `cpio_odc` |
| ZIP | 1980–2107 |
| ISO 9660 | 1900–2155 |
| XAR | 1–9999 |
| 7-Zip | 1601 and later |

For owner or group IDs longer than seven octal digits, `--format=pax` and
`--format=tar` preserve the value in a PAX header. The `ustar`, `gnutar`,
and `v7tar` selectors refuse it. The xxfclib TAR writers warn and store
65534 (nobody).

### Name and size limits

| Writer | Limits |
| --- | --- |
| xxfclib TAR and CPIO | Reject Windows device names, control characters, components ending in a dot or space, and reserved punctuation such as `:`, `<`, `>`, `"`, `\|`, `?`, and `*`. TAR files must be smaller than 8 GiB. CPIO and `--format=newc` files must be smaller than 4 GiB. |
| 7-Zip and WIM | Reject a colon, an empty or `..` component, and a trailing backslash. |
| ustar headers | Up to 100 bytes, or up to 256 bytes split at a slash into a 155-byte prefix and a 100-byte leaf field. Use `--format=pax` for longer names. |
| Native TAR | Individual files must be smaller than 8 GiB. |
| ISO 9660 | Up to 4 GiB per file and 175 bytes per path component. |
| XAR | Up to 252 path components and 4,095 bytes per path. Payloads are stored without per-member compression. |
| mtree | Escapes spaces, non-printable ASCII, `#`, `=`, and backslashes using octal sequences. |

ZIP, 7-Zip, WIM, XAR, WARC, mtree, and the xxfclib TAR writers selected by
suffix require UTF-8 member names. Native TAR selectors, CPIO, ar, and ISO 9660
can preserve the original name bytes. PAX marks such names with
`hdrcharset=BINARY`. Raw streams store only the file data.

On systems that allow backslashes in filenames, the xxfclib TAR, CPIO,
7-Zip, and WIM writers and the ZIP writer reject those names because they
treat backslashes as separators. XAR, WARC, mtree, and ISO 9660 also reject
them. Use `--format=pax` when the member name must keep a literal backslash.

### Shell archives

A shell archive uses `mkdir -p` for directories and single-quotes each name.
It writes empty files and UTF-8 text with a trailing newline and no NUL
bytes through `sed`. Other inputs use `uudecode -o`, which must be installed
to run the archive through `sh`. The `shar_dump` selector uuencodes every
file. XFileUnpacker extracts shell archives by parsing their data.

Names must use printable ASCII and fit within 255 bytes. The reader and
writer reserve quotes, backslashes, and the shell metacharacters
``<>|$`;&*?``.

### Stream filters and round trips

Zstandard, LZ4, and lzop writers emit valid streams with uncompressed
blocks. The same applies to `--compression=zstd` in ZIP and 7-Zip.
Compression levels have no effect on these writers.

The Unix compress writer (`.Z` and `.tar.Z`) uses ncompress-compatible
9- to 16-bit LZW codes in block mode. It clears the table when the
compression ratio drops after the table fills. Incompressible data can
grow by about 20%. Compression levels have no effect.

Round trips recover the original member data. A WIM also exposes its XML
table as `wim.xml`. A TAR wrapped in lzop also exposes the TAR as
`__raw_lzop__/payload.tar`. Use `--reader native:raw` to read the
original bytes of an unfiltered raw stream.

## Verification

Run the archive compatibility and capability checks against a built executable.

```text
python tests/test_archive_compat.py path/to/xfu
python tests/test_archive_feature_contract.py path/to/xfu
python tests/test_py2exe_compat.py path/to/xfu
python tests/test_nuitka_onefile_compat.py path/to/xfu
```

The archive tests exercise format variants, stream filters, corruption, path
handling, and preservation of existing output. The launcher tests cover
payload listing, testing, and extraction.

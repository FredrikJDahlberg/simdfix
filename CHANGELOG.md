# Changelog

Every release of simdfix, newest first. A release's section is its GitHub Release notes.

Until 1.0, a minor release (0.x.0) may break the API and a patch release (0.x.y) does not.
The API is the headers outside `detail/`, the code the Generator emits, `simdfix_generate()`,
what an install contains, the XML spec format and the Generator's command line.
Breaking changes come with the steps to migrate.

`.github/tag-release.sh` turns the Unreleased section into the release's section.

## [Unreleased]

## [0.2.0] - 2026-12-23

### Breaking

- **`simdifx` is now `simdfix`** in every path and namespace: headers are included as
  `org/limitless/simdfix/...` and the namespace is `org::limitless::simdfix`.
  Migrate by replacing `simdifx` with `simdfix` in includes, namespaces and CMake paths.
- **Messages are generated with `simdfix_generate()`.** The `SIMDFIX_SESSION_XML`, `SIMDFIX_APP_XML`
  and `SIMDFIX_CONFIG_XML` variables and the `GenerateMessages` target are gone, and linking
  `SimdFix::SimdFix` no longer brings in generated headers. Migrate:
  ```cmake
  # before
  set(SIMDFIX_APP_XML "${CMAKE_CURRENT_SOURCE_DIR}/app.xml")
  add_subdirectory(simdfix EXCLUDE_FROM_ALL)
  target_link_libraries(app PRIVATE SimdFix::SimdFix)
  add_dependencies(app GenerateMessages)
  # after
  add_subdirectory(simdfix EXCLUDE_FROM_ALL)
  simdfix_generate(AppMessages APP_XML app.xml)
  target_link_libraries(app PRIVATE AppMessages)
  ```
- **Include `<namespace as a path>/messages/FixMessages.hpp`** for a spec's messages, e.g.
  `org/limitless/simdfix/generated/messages/FixMessages.hpp`. `org/limitless/simdfix/Fix.hpp` now
  holds only the hand-written API.
- **`PayloadDecoder` and `encodeResend` are per spec.** The hand-written ones are now
  `decoder::BasicPayloadDecoder<Protocol, MaxFields, DataFields>` and `encoder::basicEncodeResend`.
  Each spec's generated namespace has `PayloadDecoder<Protocol>` and `encodeResend<Protocol>`, which
  fill in its field capacity and data fields. Code that uses the generated namespace, as the README
  examples do, keeps compiling. Migrate `decoder::PayloadDecoder<...>` to the generated
  `PayloadDecoder<...>`.
- **The decoder skips data fields by default.** `PayloadDecoder` takes the spec's data fields
  (e.g. `XmlDataLen`/`XmlData`) instead of none, so a payload holding SOH or `=` is read as one field.
  Pass `decoder::NoDataFields` as the second argument for the old behavior.
- **The decoder's trace is opt-in**: define `SIMDFIX_TRACE`. It used to print in every build without
  `NDEBUG`.
- **An absent repeating group reads as empty.** `GroupDecoder::wrap` no longer throws
  `std::invalid_argument`. `FieldDecoder::popGroupScope` is replaced by `truncateGroupScopes`, and
  `pushGroupScope` returns whether the scope was entered.
- **Generated headers carry a version check**: they fail to compile against the headers of a different
  simdfix release, which `org/limitless/simdfix/Version.hpp` identifies. Regenerate them after an
  upgrade; `simdfix_generate()` does so on the next build.
- **Calling the Generator directly:** its output directories must be `<root>/<namespace as a path>/messages`
  and `<root>/<namespace as a path>/config`, with `<root>` on the include path, and it writes a sixth
  header, `messages/FixMessages.hpp`. Prefer `simdfix_generate()`, which does this for you.
- **Installing** no longer installs generated headers. It installs the Generator
  (`libexec/simdfix`), the default specs (`share/simdfix`: `session.xml`, `config.xml`, `protocol.xml`)
  and `simdfix_generate()`, so a `find_package(SimdFix)` consumer generates its own messages.

### Added

- `simdfix_generate(<name> [APP_XML] [SESSION_XML] [CONFIG_XML] [NAMESPACE] [OUTPUT_DIR])`, in the
  source tree and in an install. Each spec can live in its own namespace, so one program can use several.
- The Generator's `--namespace <ns>` and `--version` options.
- A `VERSION` file; `org/limitless/simdfix/Version.hpp` (`SIMDFIX_VERSION`, `SIMDFIX_VERSION_MAJOR`, ...);
  a `SimdFixConfigVersion.cmake`, so `find_package(SimdFix 0.2)` accepts 0.2.x only.
- The headers compile with `-fno-exceptions`, which the build checks.
- A release process: `CHANGELOG.md`; `.github/tag-release.sh`, which checks CI and compares the
  benchmarks with the previous release before tagging; and the `release` workflow, which tests the tag
  and publishes a source tarball.
- README sections on FetchContent, the compiler flags a consumer needs, and releases. CI builds the
  example against an installed simdfix too.

### Fixed

- Nested repeating groups: a nested group was read from the first outer entry whatever the current
  one was, and an outer entry's fields read wrongly once its nested group had been iterated.
- A repeating group whose count is higher than its number of entries was read past the end of the
  message, and out of bounds. The missing entries now read as empty, and iteration ends early if the
  message cannot hold as many as `count()`, the number the sender claimed.
- `encoder/ResendEncoder.hpp` is compiled by the header check.
- A message with more than `MaxFields` fields wrote past the decoder's token array. It is now refused
  with the new `Result::TooManyFields`.
- A `PayloadDecoder` used for more than one message could show a field of an earlier message in a later
  one, or the wrong BeginString length, which failed validation against a `SessionContext`.
- Digits before a `=` inside a value were read as a tag: `58=x44=99` gave a field 44. Only digits between
  a SOH and a `=` are a tag now, and a tag number above 65535 no longer wraps around to another tag.
- A few complete messages were reported as `MessageFragment`, and some incomplete ones as
  `InvalidCheckSumTag`.
- Generated decoders lost fields after the 128th in a message.
- Integer and decimal getters accepted values with non-digits after the 8th digit, and the bytes 0xB0-0xB9
  as digits.
- `parse()` misread the length of a buffer of 64 KiB or more.

### Performance

- Decoding is faster than before the scanner was rewritten: 22-28% for tokenizing alone, 19-29% with
  getters, and over 55% on a mix of different messages (Apple M1 Pro). Field ends are found 64 bytes at
  a time, data fields are skipped by default at no extra scan, and a message's fields are found in one
  pass over its tags instead of a search for each. Regenerate the decoders to get the last of these.
- Encoding is 41-52% faster (Apple M1 Pro), with the same output: numbers, decimals and times are
  written eight digits at a time.

## [0.1.0] - 2026-09-25

The first tagged release: commit `4608793`, before release management existed.

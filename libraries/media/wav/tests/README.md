# wav tests

The evidence behind the Verification summary in `../README.md`.

## wav_test

`tests/test.cpp`, seven cases, on GCC, optimized Clang and ASan: every header split and
2,160 independently derived trailer combinations.

## wav_blocks_test

`tests/wav_blocks_test.cpp`, 16 cases: `input`, `output`, `from_bytes` and `to_bytes`.
Every format and up to 8 channels there and back; blocks and pieces of 1 byte to all of
it; a file cut at every byte; a sink that fails at every write; samples that are no
numbers; 2 GiB of samples refused after a small block that stays; a header that claims 4
GiB which are not there.

## wav_file_test

`tests/wav_file_test.cpp`, 12 cases, in a directory of its own: what is in the way has its
name; tones in one to three channels, loaded at another rate, against the tones at that
rate; `/dev/full` stands for a full disk; the old file is compared byte by byte after each
failure, among them an exception from the program's own function. The case of a file that
the user may not read is skipped for root, who may.

## Mutations

`tests/mutations.json` has those of the new headers, and of `reader` where it became more
lenient. Seven more of the container are in the composition's spec,
`examples/contour-wav/mutations.json` (`tools/mutate.py --spec FILE` runs either). The
fuzz, mutation and independent CLI decoding evidence is in
`research/projects/smartvektor/wav-example.md`.

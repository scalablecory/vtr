# clipboard

A clipboard for everybody in a network, as a virtual machine of Hyper-V with nothing else
on it. On one computer you open `http://clip.local` and put a text there; on the others it
is there to be copied. The program is the one of
[`hyperv-board`'s guide](../../hal/hyperv-board/USAGE.md), which shows it whole.

Everybody in that network can read the text and change it: there is no password and no
https. The text is gone when the machine goes off.

## See it run

Build the image, and make a disk of it:

```sh
tools/check.py build -p kvm-x86_64 clipboard_uefi
python3 tools/image-builder/mkvhdx.py build/kvm-x86_64/vtr/clipboard/clipboard_uefi.img clipboard.vhdx
```

[These steps](../../platforms/x86_64-uefi/README.md) make a virtual machine that starts
from it: generation 2, Secure Boot off, and a network adapter on a switch. On the
"Default Switch" only the PC itself can open the page; on an external switch everybody in
the network of the PC can. On its serial port the machine says:

```
clip.local waits for a network
serving on http://192.168.1.50:80/
serving on http://clip.local/
```

It has run so on Windows build 26300, on the "Default Switch", with the page opened by its
address. Not tried there: `clip.local` in a browser, "Shut Down", and two people at once.

## Files

- `image.cpp`: `app_main`, which calls the guide's `clipboard_machine`
  (`hal/hyperv-board/examples/clipboard_image.cpp`).

## Verification

- `clipboard_qemu` (`kvm-x86_64`): the image starts on QEMU's bus, which has no network
  adapter, and waits for one. It says so, with the place in Hyper-V Manager to add one.
- `clipboard_elsewhere_qemu`: without Hyper-V it says so and ends with 1.
- Its simulated twin is `clipboard_day`, in `hal/hyperv-board` with the program: the
  machine on a simulated host, whose adapter is taken away and replaced while somebody
  reads. What strangers put on it: `hyperv_board_clipboard_test` and
  `hyperv_board_clipboard_page_test` there.

## Limits

- One text of at most 32 KiB, and no history. Of two people who put one at the same time
  the later wins.
- Hyper-V alone, on x86-64.

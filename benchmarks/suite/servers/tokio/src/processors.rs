//! How many processors this program may use. The standard library's `available_parallelism`, by
//! which Tokio chooses its number of threads, says it on Linux. On Windows it says how many the
//! computer has, whatever part of them the program was given.

use std::{io, thread};

#[cfg(not(windows))]
pub fn given() -> io::Result<usize> {
    Ok(thread::available_parallelism()?.get())
}

#[cfg(windows)]
pub fn given() -> io::Result<usize> {
    use windows_sys::Win32::System::Threading::{GetCurrentProcess, GetProcessAffinityMask};

    let (mut ours, mut computers) = (0, 0);
    // SAFETY: both are written before it returns, and the handle of the own process needs no end.
    if unsafe { GetProcessAffinityMask(GetCurrentProcess(), &mut ours, &mut computers) } == 0 {
        return Err(io::Error::last_os_error());
    }
    match ours.count_ones() as usize {
        // It has threads in several groups of 64 processors, which one mask cannot say.
        0 => Ok(thread::available_parallelism()?.get()),
        some => Ok(some),
    }
}

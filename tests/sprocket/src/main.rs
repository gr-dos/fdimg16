// SPDX-License-Identifier: MIT
//! xcheck IMAGE OUT [UNREADABLE-SECTOR...]
//!
//! The allocated-only image Sprocket would make of the floppy IMAGE:
//! Sprocket's planner (`sprocket::imaging::fat::plan`) says which
//! sectors need not be read, and OUT is IMAGE with those sectors zeros.
//! The sectors listed cannot be read: the planner is told so when it
//! asks for one, and in OUT they are zeros, as in an image FDIMG makes
//! with `--recover`.  Exits with 1, and no OUT, if the planner refuses
//! the disk.

use sprocket::imaging::fat::{Disk, Error, Reader, plan};
use std::convert::Infallible;
use std::process::exit;

const SECTOR: usize = 512;

struct Floppy {
    data: Vec<u8>,
    unreadable: Vec<u32>,
}

impl Reader for Floppy {
    type Error = Infallible;

    fn read(&mut self, start: u32, count: u32) -> Result<Vec<Option<Vec<u8>>>, Infallible> {
        Ok((start..start + count)
            .map(|unit| {
                let at = unit as usize * SECTOR;
                if self.unreadable.contains(&unit) || at + SECTOR > self.data.len() {
                    None
                } else {
                    Some(self.data[at..at + SECTOR].to_vec())
                }
            })
            .collect())
    }
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() < 3 {
        eprintln!("usage: xcheck IMAGE OUT [UNREADABLE-SECTOR...]");
        exit(2);
    }
    let data = std::fs::read(&args[1]).unwrap_or_else(|e| {
        eprintln!("xcheck: {}: {e}", args[1]);
        exit(2);
    });
    let unreadable: Vec<u32> = args[3..]
        .iter()
        .map(|s| {
            s.parse().unwrap_or_else(|_| {
                eprintln!("xcheck: {s} is not a sector number");
                exit(2);
            })
        })
        .collect();
    let disk = Disk {
        units: (data.len() / SECTOR) as u32,
        unit_size: SECTOR as u16,
        partitioned: false,
    };
    let mut floppy = Floppy { data, unreadable };
    let planned = match plan(&mut floppy, disk) {
        Ok(p) => p,
        Err(Error::Refused(why)) => {
            println!("sprocket refuses: {why}");
            exit(1);
        }
        Err(Error::Read(never)) => match never {},
    };
    let mut out = floppy.data;
    for (start, end) in planned.skip {
        out[start as usize * SECTOR..end as usize * SECTOR].fill(0);
    }
    for unit in floppy.unreadable {
        let at = unit as usize * SECTOR;
        out[at..at + SECTOR].fill(0);
    }
    std::fs::write(&args[2], out).unwrap_or_else(|e| {
        eprintln!("xcheck: {}: {e}", args[2]);
        exit(2);
    });
}

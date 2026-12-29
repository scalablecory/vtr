//! Argon2id, beside the threads that answer requests.

use std::{error::Error, thread::available_parallelism};

use argon2::{Argon2, PasswordHash, PasswordHasher, PasswordVerifier};
use tokio::{sync::Semaphore, task::spawn_blocking};

pub struct Passwords {
    /// As many at once as there are processors: more would be no faster, and each takes 19 MiB.
    turns: Semaphore,
    /// For an email that nobody has: the usual cost, and a hash of no password.
    nobodys: String,
}

impl Passwords {
    pub fn new() -> Result<Self, Box<dyn Error>> {
        let mut nothing = [0; 32];
        getrandom::fill(&mut nothing)?;
        Ok(Self {
            turns: Semaphore::new(available_parallelism()?.get()),
            nobodys: Argon2::default().hash_password(&nothing)?.to_string(),
        })
    }

    /// Whether `password` is the one of the PHC line. Without a line it costs the same, so that
    /// the time does not tell who has one.
    pub async fn check(&'static self, password: String, line: Option<String>) -> bool {
        let there = line.is_some();
        let line = line.unwrap_or_else(|| self.nobodys.clone());
        let turn = self.turns.acquire().await;
        let right = spawn_blocking(move || {
            let _turn = turn; // it goes on when the client has gone
            let hash = PasswordHash::new(&line).inspect_err(|why| {
                tracing::error!("a kept password is not a PHC line: {why}");
            });
            hash.is_ok_and(|hash| {
                Argon2::default()
                    .verify_password(password.as_bytes(), &hash)
                    .is_ok()
            })
        });
        right.await.unwrap_or(false) && there
    }
}

//! memcached. One that does not answer is a miss, never a failure.

use std::{
    io,
    net::SocketAddr,
    pin::pin,
    sync::atomic::{AtomicU64, Ordering::Relaxed},
    task::Poll,
    time::{Duration, Instant},
};

use deadpool::managed::{
    self, BuildError, Metrics, Object, Pool, QueueMode, RecycleError, RecycleResult,
};
use futures::poll;
use memcache_async::ascii::Protocol;
use tokio::{io::BufWriter, net::TcpStream, time::timeout};

use crate::models::ClientCounters;

/// memcached takes 1,024, some of which are left for who looks at it.
const MOST_CONNECTIONS: usize = 1000;
const PATIENCE: Duration = Duration::from_secs(1);

pub struct Cache {
    pool: Pool<Manager>,
    waited: AtomicU64,
    waited_ns: AtomicU64,
}

struct Manager {
    address: SocketAddr,
}

struct Connection {
    protocol: Protocol<BufWriter<TcpStream>>,
    /// Between a command and the end of its answer. A request whose client has gone is dropped at
    /// any await, and the next one here would read the answer meant for it.
    owes_an_answer: bool,
}

impl managed::Manager for Manager {
    type Type = Connection;
    type Error = io::Error;

    async fn create(&self) -> io::Result<Connection> {
        let stream = TcpStream::connect(self.address).await?;
        stream.set_nodelay(true)?;
        Ok(Connection {
            protocol: Protocol::new(BufWriter::new(stream)),
            owes_an_answer: false,
        })
    }

    async fn recycle(&self, connection: &mut Connection, _: &Metrics) -> RecycleResult<io::Error> {
        if connection.owes_an_answer {
            return Err(RecycleError::message("it still owes an answer"));
        }
        Ok(())
    }
}

impl Cache {
    pub fn new(address: SocketAddr) -> Result<Self, BuildError> {
        let pool = Pool::builder(Manager { address })
            .max_size(MOST_CONNECTIONS)
            // After a burst the same few go on being used.
            .queue_mode(QueueMode::Lifo)
            .build()?;
        Ok(Self {
            pool,
            waited: AtomicU64::new(0),
            waited_ns: AtomicU64::new(0),
        })
    }

    pub async fn get(&self, key: &str) -> Option<Vec<u8>> {
        self.ask(async |protocol| match protocol.get(key).await {
            Ok(value) => Ok(Some(value)),
            Err(why) if why.kind() == io::ErrorKind::NotFound => Ok(None),
            Err(why) => Err(why),
        })
        .await?
    }

    /// Puts a value there that is not there yet. Of this client's commands `add` waits for the
    /// answer, `set` does not.
    pub async fn add(&self, key: &str, value: &[u8], seconds: u32) {
        self.ask(
            async |protocol| match protocol.add(key, value, seconds).await {
                Err(why) if why.kind() == io::ErrorKind::AlreadyExists => Ok(()),
                done => done,
            },
        )
        .await;
    }

    pub async fn delete(&self, key: &str) {
        self.ask(async |protocol| {
            protocol.delete(key).await?;
            // The client does not wait for the answer to a delete; the one to this comes after it.
            protocol.version().await
        })
        .await;
    }

    pub fn counters(&self) -> ClientCounters {
        ClientCounters {
            open: self.pool.status().size,
            behind: 0,
            waited: self.waited.load(Relaxed),
            waited_ns: self.waited_ns.load(Relaxed),
        }
    }

    /// The answer, or None when there is none in time.
    async fn ask<T>(
        &self,
        command: impl AsyncFnOnce(&mut Protocol<BufWriter<TcpStream>>) -> io::Result<T>,
    ) -> Option<T> {
        let answer = async {
            let mut connection = self.connection().await?;
            connection.owes_an_answer = true;
            let answer = command(&mut connection.protocol).await.ok()?;
            connection.owes_an_answer = false;
            Some(answer)
        };
        timeout(PATIENCE, answer).await.ok()?
    }

    async fn connection(&self) -> Option<Object<Manager>> {
        let mut lent = pin!(self.pool.get());
        if let Poll::Ready(lent) = poll!(lent.as_mut()) {
            return lent.ok();
        }
        let since = Instant::now();
        let lent = lent.await;
        self.waited.fetch_add(1, Relaxed);
        self.waited_ns
            .fetch_add(since.elapsed().as_nanos() as u64, Relaxed);
        lent.ok()
    }
}

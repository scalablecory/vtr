//! A runtime's connections to PostgreSQL, after `src/pg/database.rs` of the entry, and the cache of
//! /cached-queries, after its `src/main_sqlx.rs` (see main.rs). Unlike there, a connection that
//! ends is made again, and what the cache lacks is read.

use std::{
    borrow::Cow,
    pin::pin,
    sync::{
        Arc,
        atomic::{AtomicUsize, Ordering::Relaxed},
    },
    time::Duration,
};

use arc_swap::ArcSwapOption;
use futures::{TryStreamExt, future::try_join_all, stream::FuturesUnordered};
use quick_cache::sync::Cache;
use serde::Serialize;
use shop::error::Failure;
use tokio::{task::JoinHandle, time::sleep, try_join};
use tokio_postgres::{Client, Config, Error, NoTls, Row, Statement, types::ToSql};

pub const ROWS: usize = 10_000;
pub const CONNECT_PATIENCE: Duration = Duration::from_secs(15);

const WORLD: &str = "select id, randomnumber from world where id = $1";
const RENEW: &str = "
with locked as (
  select id from world where id = any($1::int[]) order by id for no key update
)
update world w set randomnumber = n.number
  from unnest($1::int[], $2::int[]) as n(id, number) join locked using (id)
 where w.id = n.id";
const CACHED: &str = "select id, randomnumber from cachedworld where id = $1";
const ALL_CACHED: &str = "select id, randomnumber from cachedworld";
const FORTUNES: &str = "select id, message from fortune";

#[derive(Clone, Copy, Serialize)]
pub struct World {
    pub id: i32,
    #[serde(rename = "randomNumber")]
    pub random_number: i32,
}

impl From<Row> for World {
    fn from(row: Row) -> Self {
        Self {
            id: row.get(0),
            random_number: row.get(1),
        }
    }
}

pub struct Fortune {
    pub id: i32,
    pub message: Cow<'static, str>,
}

/// One, and the statements that are prepared on it. Many requests use it at once: tokio-postgres
/// sends their statements behind each other without waiting, each with a Sync.
pub struct Connection {
    client: Client,
    world: Statement,
    renew: Statement,
    cached: Statement,
    fortunes: Statement,
}

impl Connection {
    pub async fn world(&self, id: i32) -> Result<World, Error> {
        Ok(self.client.query_one(&self.world, &[&id]).await?.into())
    }

    /// A statement for each, all of them on their way at once.
    pub async fn worlds(&self, ids: impl Iterator<Item = i32>) -> Result<Vec<World>, Error> {
        let reading: FuturesUnordered<_> = ids.map(|id| self.world(id)).collect();
        reading.try_collect().await
    }

    pub async fn renew(&self, worlds: &[World]) -> Result<(), Error> {
        let (ids, numbers): (Vec<_>, Vec<_>) = worlds
            .iter()
            .map(|world| (world.id, world.random_number))
            .unzip();
        self.client.execute(&self.renew, &[&ids, &numbers]).await?;
        Ok(())
    }

    pub async fn fortunes(&self) -> Result<Vec<Fortune>, Error> {
        let none: [&(dyn ToSql + Sync); 0] = [];
        let mut rows = pin!(self.client.query_raw(&self.fortunes, none).await?);
        let mut fortunes = Vec::new();
        while let Some(row) = rows.try_next().await? {
            fortunes.push(Fortune {
                id: row.get(0),
                message: Cow::Owned(row.get(1)),
            });
        }
        Ok(fortunes)
    }

    async fn cached_world(&self, id: i32) -> Result<World, Error> {
        Ok(self.client.query_one(&self.cached, &[&id]).await?.into())
    }
}

/// Empty while there is no connection.
type Place = ArcSwapOption<Connection>;

pub struct Connections {
    places: Vec<Arc<Place>>,
    next: AtomicUsize,
}

impl Connections {
    /// Fails when PostgreSQL is not there.
    pub async fn open(config: &Config, count: usize) -> Result<Self, Error> {
        let connected = try_join_all((0..count).map(|_| connect(config))).await?;
        let places = connected
            .into_iter()
            .map(|(connection, running)| {
                let place = Arc::new(Place::from_pointee(connection));
                tokio::spawn(keep_connected(config.clone(), Arc::clone(&place), running));
                place
            })
            .collect();
        Ok(Self {
            places,
            next: AtomicUsize::new(0),
        })
    }

    /// Each in turn, of those that are there.
    pub fn one(&self) -> Result<Arc<Connection>, Failure> {
        let first = self.next.fetch_add(1, Relaxed);
        (0..self.places.len())
            .find_map(|n| self.places[first.wrapping_add(n) % self.places.len()].load_full())
            .ok_or(Failure::Busy)
    }
}

/// Rows of `cachedworld` in the server's memory, for all runtimes.
pub struct CachedWorlds(Cache<i32, World>);

impl CachedWorlds {
    /// With all of the table.
    pub async fn filled(config: &Config) -> Result<Self, Error> {
        let (client, connection) = config.connect(NoTls).await?;
        let running = tokio::spawn(connection);
        // quick_cache divides its limit among shards, and the rows do not fall into them evenly:
        // with a limit of ROWS some would have to go again.
        let worlds = Cache::new(2 * ROWS);
        for row in client.query(ALL_CACHED, &[]).await? {
            let world = World::from(row);
            worlds.insert(world.id, world);
        }
        drop(client);
        running.await.expect("a connection does not panic")?;
        Ok(Self(worlds))
    }

    /// When several requests miss a row at the same time, one of them reads it.
    pub async fn find(&self, id: i32, connections: &Connections) -> Result<World, Failure> {
        if let Some(world) = self.0.get(&id) {
            return Ok(world);
        }
        let read = async { Ok(connections.one()?.cached_world(id).await?) };
        self.0.get_or_insert_async(&id, read).await
    }
}

/// Ends with the connection.
type Running = JoinHandle<Result<(), Error>>;

async fn connect(config: &Config) -> Result<(Connection, Running), Error> {
    let (client, connection) = config.connect(NoTls).await?;
    let running = tokio::spawn(connection);
    let (world, renew, cached, fortunes) = try_join!(
        client.prepare(WORLD),
        client.prepare(RENEW),
        client.prepare(CACHED),
        client.prepare(FORTUNES),
    )?;
    let connection = Connection {
        client,
        world,
        renew,
        cached,
        fortunes,
    };
    Ok((connection, running))
}

/// Makes the connection of one place again whenever it ends.
async fn keep_connected(config: Config, place: Arc<Place>, mut running: Running) {
    const PAUSE: Duration = Duration::from_millis(250);
    loop {
        let ended = running.await;
        place.store(None);
        tracing::warn!("a connection to PostgreSQL ended: {ended:?}");
        running = loop {
            sleep(PAUSE).await;
            if let Ok((connection, running)) = connect(&config).await {
                place.store(Some(Arc::new(connection)));
                break running;
            }
        }
    }
}

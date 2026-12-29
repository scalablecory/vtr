//! The tests of techempower.md, beside the shop.

use std::num::IntErrorKind;

use axum::{
    Json, Router,
    extract::State,
    http::{HeaderValue, header::SERVER},
    middleware::map_response,
    response::Response,
    routing::get,
};
use futures::future::try_join_all;
use serde::{Deserialize, Deserializer, Serialize};
use tokio_postgres::{Client, Row, Statement};

use crate::{
    AppState,
    calls::{Answer, Query},
    error::Failure,
    store::Store,
};

const ROWS: usize = 10_000;

/// Prepared on each shared connection, as the shop's are.
pub struct Statements {
    world: Statement,
    renew: Statement,
}

impl Statements {
    pub async fn prepare(client: &Client) -> Result<Self, tokio_postgres::Error> {
        Ok(Self {
            world: client
                .prepare("select id, randomnumber from world where id = $1")
                .await?,
            renew: client
                .prepare(
                    "with locked as (
                       select id from world where id = any($1::int[]) order by id for no key update
                     )
                     update world w set randomnumber = n.number
                       from unnest($1::int[], $2::int[]) as n(id, number) join locked using (id)
                      where w.id = n.id",
                )
                .await?,
        })
    }
}

#[derive(Serialize)]
#[serde(rename_all = "camelCase")]
struct World {
    id: i32,
    random_number: i32,
}

#[derive(Serialize)]
struct Message {
    message: &'static str,
}

/// From 1 to 500; what is no number counts as 1.
struct Count(usize);

impl Default for Count {
    fn default() -> Self {
        Self(1)
    }
}

impl<'de> Deserialize<'de> for Count {
    fn deserialize<D: Deserializer<'de>>(deserializer: D) -> Result<Self, D::Error> {
        let text = String::deserialize(deserializer)?;
        Ok(Self(match text.parse::<i64>() {
            Ok(number) => number.clamp(1, 500) as usize,
            Err(why) if *why.kind() == IntErrorKind::PosOverflow => 500,
            Err(_) => 1,
        }))
    }
}

#[derive(Deserialize)]
struct Queries {
    #[serde(default)]
    queries: Count,
}

pub fn router() -> Router<AppState> {
    Router::new()
        .route("/plaintext", get(async || "Hello, World!"))
        .route("/json", get(json))
        .route("/db", get(db))
        .route("/queries", get(queries))
        .route("/updates", get(updates))
        // hyper sends none by itself, and the rules ask for one.
        .layer(map_response(async |mut response: Response| {
            response
                .headers_mut()
                .insert(SERVER, HeaderValue::from_static("axum"));
            response
        }))
}

async fn json() -> Json<Message> {
    Json(Message {
        message: "Hello, World!",
    })
}

async fn db(State(shop): State<AppState>) -> Answer<World> {
    Ok(Json(shop.store.world(random()).await?))
}

async fn queries(
    State(shop): State<AppState>,
    Query(Queries { queries }): Query<Queries>,
) -> Answer<Vec<World>> {
    let ids: Vec<_> = (0..queries.0).map(|_| random()).collect();
    Ok(Json(shop.store.worlds(&ids).await?))
}

async fn updates(
    State(shop): State<AppState>,
    Query(Queries { queries }): Query<Queries>,
) -> Answer<Vec<World>> {
    let ids: Vec<_> = rand::seq::index::sample(&mut rand::rng(), ROWS, queries.0)
        .iter()
        .map(|index| index as i32 + 1)
        .collect();
    let mut worlds = shop.store.worlds(&ids).await?;
    for world in &mut worlds {
        world.random_number = random();
    }
    shop.store.renew(&worlds).await?;
    Ok(Json(worlds))
}

/// An id, or a number to keep.
fn random() -> i32 {
    rand::random_range(1..=ROWS as i32)
}

impl Store {
    async fn world(&self, id: i32) -> Result<World, Failure> {
        let on = self.shared()?;
        let row = on.client.query_one(&on.techempower.world, &[&id]).await;
        on.answered();
        Ok(World::from(&row?))
    }

    /// A statement for each, all of them on their way at once.
    async fn worlds(&self, ids: &[i32]) -> Result<Vec<World>, Failure> {
        let on = self.shared()?;
        let rows = try_join_all(ids.iter().map(async |id| {
            on.client
                .query_one(&on.techempower.world, &[id])
                .await
                .map(|row| World::from(&row))
        }))
        .await;
        on.answered();
        Ok(rows?)
    }

    async fn renew(&self, worlds: &[World]) -> Result<(), Failure> {
        let (ids, numbers): (Vec<_>, Vec<_>) = worlds
            .iter()
            .map(|world| (world.id, world.random_number))
            .unzip();
        let on = self.shared()?;
        let done = on
            .client
            .execute(&on.techempower.renew, &[&ids, &numbers])
            .await;
        on.answered();
        done?;
        Ok(())
    }
}

impl From<&Row> for World {
    fn from(row: &Row) -> Self {
        Self {
            id: row.get(0),
            random_number: row.get(1),
        }
    }
}

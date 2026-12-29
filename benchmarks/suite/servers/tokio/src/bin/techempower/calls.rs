//! The seven tests. The failures and the names in the query are techempower.md's.

use std::num::IntErrorKind;

use axum::{
    Json,
    extract::{FromRequestParts, State},
    response::Html,
};
use rand::{distr::Uniform, prelude::*};
use serde::{Deserialize, Deserializer, Serialize};
use shop::error::Failure;
use yarte::Template;

use crate::{
    AppState,
    database::{Fortune, ROWS, World},
};

/// axum's own, whose refusal is the contract's.
#[derive(FromRequestParts)]
#[from_request(via(axum::extract::Query), rejection(Failure))]
pub struct Query<T>(T);

type Answer<T> = Result<Json<T>, Failure>;

#[derive(Serialize)]
pub struct Message {
    message: &'static str,
}

#[derive(Template)]
#[template(path = "fortunes.html.hbs")]
struct FortunesPage<'a> {
    fortunes: &'a Vec<Fortune>,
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
pub struct Queries {
    #[serde(default)]
    queries: Count,
}

#[derive(Deserialize)]
pub struct Cached {
    #[serde(default)]
    count: Count,
}

pub async fn plaintext() -> &'static str {
    "Hello, World!"
}

pub async fn json() -> Json<Message> {
    Json(Message {
        message: "Hello, World!",
    })
}

pub async fn db(State(app): State<AppState>) -> Answer<World> {
    let id = random_id(&mut rand::rng());
    Ok(Json(app.connections.one()?.world(id).await?))
}

pub async fn queries(
    State(app): State<AppState>,
    Query(Queries { queries }): Query<Queries>,
) -> Answer<Vec<World>> {
    Ok(Json(
        app.connections.one()?.worlds(random_ids(queries.0)).await?,
    ))
}

pub async fn updates(
    State(app): State<AppState>,
    Query(Queries { queries }): Query<Queries>,
) -> Answer<Vec<World>> {
    let mut rng = SmallRng::from_rng(&mut rand::rng());
    // All differ, which the entry does not see to.
    let ids = rand::seq::index::sample(&mut rng, ROWS, queries.0);
    let ids = ids.into_iter().map(|index| index as i32 + 1);

    let on = app.connections.one()?;
    let mut worlds = on.worlds(ids).await?;
    for world in &mut worlds {
        world.random_number = random_id(&mut rng);
    }
    on.renew(&worlds).await?;
    Ok(Json(worlds))
}

pub async fn cached_queries(
    State(app): State<AppState>,
    Query(Cached { count }): Query<Cached>,
) -> Answer<Vec<World>> {
    let mut worlds = Vec::with_capacity(count.0);
    for id in random_ids(count.0) {
        worlds.push(app.worlds.find(id, &app.connections).await?);
    }
    Ok(Json(worlds))
}

pub async fn fortunes(State(app): State<AppState>) -> Result<Html<String>, Failure> {
    let mut fortunes = app.connections.one()?.fortunes().await?;
    fortunes.push(Fortune {
        id: 0,
        message: "Additional fortune added at request time.".into(),
    });
    fortunes.sort_by(|a, b| a.message.cmp(&b.message));
    let page = FortunesPage {
        fortunes: &fortunes,
    };
    Ok(Html(
        page.call().expect("a String takes all that is written"),
    ))
}

/// Of a row, or a number to keep.
fn random_id(rng: &mut impl Rng) -> i32 {
    rng.random_range(1..=ROWS as i32)
}

fn random_ids(count: usize) -> impl Iterator<Item = i32> + Send {
    let all = Uniform::new_inclusive(1, ROWS as i32).expect("1 is less than ROWS");
    SmallRng::from_rng(&mut rand::rng())
        .sample_iter(all)
        .take(count)
}

//! What the shop is asked, and what it answers. The order of the members is the contract's.

use std::{fmt, marker::PhantomData};

use chrono::{DateTime, SecondsFormat, Utc};
use serde::{
    Deserialize, Deserializer, Serialize, Serializer,
    de::{MapAccess, Visitor, value::MapAccessDeserializer},
};

const LARGEST: i64 = (1 << 53) - 1;

/// A whole number that can only be one from `LEAST` to `MOST`.
#[derive(Clone, Copy, Deserialize)]
#[serde(try_from = "i64")]
pub struct Whole<const LEAST: i64, const MOST: i64>(i64);

impl<const LEAST: i64, const MOST: i64> TryFrom<i64> for Whole<LEAST, MOST> {
    type Error = String;

    fn try_from(value: i64) -> Result<Self, String> {
        if (LEAST..=MOST).contains(&value) {
            Ok(Self(value))
        } else {
            Err(format!("{value} is not from {LEAST} to {MOST}"))
        }
    }
}

impl<const LEAST: i64, const MOST: i64> Whole<LEAST, MOST> {
    pub fn get(self) -> i64 {
        self.0
    }
}

pub type Id = Whole<1, LARGEST>;
pub type After = Whole<0, LARGEST>;
pub type Category = Whole<1, { i32::MAX as i64 }>;
pub type Quantity = Whole<1, 100>;

/// A JSON object. serde alone would take a list of the members' values for one too.
pub struct Object<T>(pub T);

impl<'de, T: Deserialize<'de>> Deserialize<'de> for Object<T> {
    fn deserialize<D: Deserializer<'de>>(deserializer: D) -> Result<Self, D::Error> {
        struct Members<T>(PhantomData<T>);

        impl<'de, T: Deserialize<'de>> Visitor<'de> for Members<T> {
            type Value = Object<T>;

            fn expecting(&self, f: &mut fmt::Formatter) -> fmt::Result {
                f.write_str("an object")
            }

            fn visit_map<A: MapAccess<'de>>(self, members: A) -> Result<Object<T>, A::Error> {
                T::deserialize(MapAccessDeserializer::new(members)).map(Object)
            }
        }

        deserializer.deserialize_map(Members(PhantomData))
    }
}

#[derive(Deserialize)]
pub struct LoginRequest {
    pub email: String,
    pub password: String,
}

#[derive(Serialize)]
pub struct LoginAnswer {
    pub token: String,
    #[serde(serialize_with = "to_the_second")]
    pub expires_at: DateTime<Utc>,
}

#[derive(Serialize)]
pub struct Customer {
    pub id: i64,
    pub name: String,
    pub email: String,
}

#[derive(Deserialize)]
pub struct PageRequest {
    pub category: Category,
    pub after: Option<After>,
}

#[derive(Serialize)]
pub struct ProductSummary {
    pub id: i64,
    pub name: String,
    pub price_cents: i32,
    pub stock: i32,
}

#[derive(Serialize)]
pub struct ProductPage {
    pub products: Vec<ProductSummary>,
    pub next: Option<i64>,
}

#[derive(Serialize)]
pub struct Product {
    pub id: i64,
    pub name: String,
    pub description: String,
    pub price_cents: i32,
    pub stock: i32,
}

#[derive(Deserialize)]
pub struct OrderRequest {
    pub lines: Vec<Object<OrderLineRequest>>,
}

#[derive(Deserialize)]
pub struct OrderLineRequest {
    pub product_id: Id,
    pub quantity: Quantity,
}

#[derive(Serialize)]
pub struct OrderSummary {
    pub id: i64,
    #[serde(serialize_with = "to_the_second")]
    pub placed_at: DateTime<Utc>,
    pub total_cents: i64,
}

#[derive(Serialize)]
pub struct OrderList {
    pub orders: Vec<OrderSummary>,
}

#[derive(Serialize)]
pub struct OrderLine {
    pub product_id: i64,
    pub name: String,
    pub quantity: i32,
    pub price_cents: i32,
}

#[derive(Serialize)]
pub struct Order {
    pub id: i64,
    #[serde(serialize_with = "to_the_second")]
    pub placed_at: DateTime<Utc>,
    pub total_cents: i64,
    pub lines: Vec<OrderLine>,
}

#[derive(Serialize)]
pub struct ClientCounters {
    pub open: usize,
    pub behind: u64,
    pub waited: u64,
    pub waited_ns: u64,
}

#[derive(Serialize)]
pub struct Counters {
    pub postgres: ClientCounters,
    pub memcached: ClientCounters,
    pub busy_ns: [u64; 0],
}

fn to_the_second<S: Serializer>(time: &DateTime<Utc>, serializer: S) -> Result<S::Ok, S::Error> {
    serializer.serialize_str(&time.to_rfc3339_opts(SecondsFormat::Secs, true))
}

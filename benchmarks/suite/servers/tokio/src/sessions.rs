//! Who a token stands for: from memcached, else from PostgreSQL.

use std::ops::RangeInclusive;

use axum::{
    extract::FromRequestParts,
    http::{header::AUTHORIZATION, request::Parts},
};
use base64::{Engine, engine::general_purpose::URL_SAFE_NO_PAD};
use chrono::{DateTime, SubsecRound, TimeDelta, Utc};
use deadpool_postgres::Object as Lent;
use sha2::{Digest, Sha256};

use crate::{
    AppState,
    error::Failure,
    models::{Customer, LoginAnswer},
    store::{sign_in, sign_out},
};

const LIFETIME: TimeDelta = TimeDelta::days(30);
/// For each value another number, so that sessions which came together do not end together.
const CACHE_SECONDS: RangeInclusive<i64> = 150..=300;

pub struct Session {
    pub customer: Customer,
    pub expires: DateTime<Utc>,
}

/// The SHA-256 of a token, which is all that the shop keeps of it.
pub struct TokenHash([u8; 32]);

impl TokenHash {
    fn of(token: &str) -> Self {
        Self(Sha256::digest(token).into())
    }

    fn key(&self) -> String {
        format!("session:{}", hex::encode(self.0))
    }
}

/// The first argument of each call that needs a token.
pub struct SignedIn {
    pub customer: Customer,
    pub token: TokenHash,
}

impl FromRequestParts<AppState> for SignedIn {
    type Rejection = Failure;

    async fn from_request_parts(parts: &mut Parts, shop: &AppState) -> Result<Self, Failure> {
        let token = bearer(parts).ok_or(Failure::NotSignedIn)?;
        let token = TokenHash::of(token);
        let customer = find(shop, &token).await?.ok_or(Failure::NotSignedIn)?;
        Ok(Self { customer, token })
    }
}

fn bearer(parts: &Parts) -> Option<&str> {
    let (scheme, token) = parts
        .headers
        .get(AUTHORIZATION)?
        .to_str()
        .ok()?
        .split_once(' ')?;
    scheme.eq_ignore_ascii_case("bearer").then(|| token.trim())
}

pub async fn begin(shop: AppState, lent: Lent, customer: Customer) -> Result<LoginAnswer, Failure> {
    let mut secret = [0; 32];
    getrandom::fill(&mut secret).map_err(|_| Failure::Busy)?;
    let token = URL_SAFE_NO_PAD.encode(secret);
    let hash = TokenHash::of(&token);
    let expires = Utc::now().trunc_subsecs(0) + LIFETIME;
    sign_in(lent, &hash.0, customer.id, expires).await?;
    keep(shop, &hash.key(), &Session { customer, expires }).await;
    Ok(LoginAnswer {
        token,
        expires_at: expires,
    })
}

pub async fn end(shop: AppState, lent: Lent, token: TokenHash) -> Result<(), Failure> {
    sign_out(lent, &token.0).await?;
    shop.cache.delete(&token.key()).await;
    Ok(())
}

async fn find(shop: AppState, token: &TokenHash) -> Result<Option<Customer>, Failure> {
    let key = token.key();
    if let Some(value) = shop.cache.get(&key).await
        && let Some(session) = parse(&value)
        && session.expires > Utc::now()
    {
        return Ok(Some(session.customer));
    }
    let Some(session) = shop.store.session(&token.0).await? else {
        return Ok(None);
    };
    keep(shop, &key, &session).await;
    Ok(Some(session.customer))
}

async fn keep(shop: AppState, key: &str, session: &Session) {
    let left = (session.expires - Utc::now())
        .num_seconds()
        .min(rand::random_range(CACHE_SECONDS));
    if left < 1 {
        return; // to memcached 0 means for ever
    }
    let Customer { id, name, email } = &session.customer;
    let value = format!("{id}\n{}\n{email}\n{name}", session.expires.timestamp());
    shop.cache.add(key, value.as_bytes(), left as u32).await;
}

fn parse(value: &[u8]) -> Option<Session> {
    let mut lines = std::str::from_utf8(value).ok()?.splitn(4, '\n');
    let id = lines.next()?.parse().ok()?;
    let expires = DateTime::from_timestamp(lines.next()?.parse().ok()?, 0)?;
    let email = lines.next()?.to_owned();
    let name = lines.next()?.to_owned();
    Some(Session {
        customer: Customer { id, name, email },
        expires,
    })
}

//! The eight calls, and the counters.

use std::collections::HashSet;

use axum::{
    Json,
    extract::{FromRequest, FromRequestParts, State},
    http::{StatusCode, header::LOCATION},
    response::IntoResponse,
};

use crate::{
    AppState,
    error::Failure,
    models::*,
    sessions::{self, SignedIn},
    store::to_its_end,
};

/// axum's own extractors, whose refusals are the contract's.
#[derive(FromRequest)]
#[from_request(via(axum::Json), rejection(Failure))]
pub struct Body<T>(T);

#[derive(FromRequestParts)]
#[from_request(via(axum::extract::Path), rejection(Failure))]
pub struct Path<T>(T);

#[derive(FromRequestParts)]
#[from_request(via(axum::extract::Query), rejection(Failure))]
pub struct Query<T>(pub T);

pub type Answer<T> = Result<Json<T>, Failure>;

pub async fn login(
    State(shop): State<AppState>,
    Body(Object(LoginRequest { email, password })): Body<Object<LoginRequest>>,
) -> Answer<LoginAnswer> {
    // No text in PostgreSQL has one.
    if email.contains('\0') {
        return Err(Failure::BadRequest);
    }
    let (customer, line) = match shop.store.account(&email).await? {
        Some(account) => {
            let customer = Customer {
                id: account.id,
                name: account.name,
                email,
            };
            (Some(customer), Some(account.password_line))
        }
        None => (None, None),
    };
    let right = shop.passwords.check(password, line).await;
    let customer = customer
        .filter(|_| right)
        .ok_or(Failure::WrongEmailOrPassword)?;
    let lent = shop.store.lend().await?;
    to_its_end(sessions::begin(shop, lent, customer))
        .await
        .map(Json)
}

pub async fn logout(
    State(shop): State<AppState>,
    signed_in: SignedIn,
) -> Result<StatusCode, Failure> {
    let lent = shop.store.lend().await?;
    to_its_end(sessions::end(shop, lent, signed_in.token)).await?;
    Ok(StatusCode::NO_CONTENT)
}

pub async fn me(signed_in: SignedIn) -> Json<Customer> {
    Json(signed_in.customer)
}

pub async fn products(
    State(shop): State<AppState>,
    _: SignedIn,
    Query(page): Query<PageRequest>,
) -> Answer<ProductPage> {
    let after = page.after.map_or(0, After::get);
    // The type Category ends where an i32 does.
    Ok(Json(
        shop.store
            .products(page.category.get() as i32, after)
            .await?,
    ))
}

pub async fn product(
    State(shop): State<AppState>,
    _: SignedIn,
    Path(id): Path<Id>,
) -> Answer<Product> {
    shop.store
        .product(id.get())
        .await?
        .map(Json)
        .ok_or(Failure::NotFound)
}

pub async fn place_order(
    State(shop): State<AppState>,
    SignedIn { customer, .. }: SignedIn,
    Body(Object(OrderRequest { lines })): Body<Object<OrderRequest>>,
) -> Result<impl IntoResponse, Failure> {
    let mut seen = HashSet::new();
    if !(1..=10).contains(&lines.len())
        || !lines
            .iter()
            .all(|Object(line)| seen.insert(line.product_id.get()))
    {
        return Err(Failure::BadRequest);
    }
    let order = shop
        .store
        .place_order(customer.id, &lines)
        .await?
        .ok_or(Failure::NotAvailable)?;
    let location = format!("/orders/{}", order.id);
    Ok((StatusCode::CREATED, [(LOCATION, location)], Json(order)))
}

pub async fn orders(
    State(shop): State<AppState>,
    SignedIn { customer, .. }: SignedIn,
) -> Answer<OrderList> {
    Ok(Json(shop.store.orders(customer.id).await?))
}

pub async fn order(
    State(shop): State<AppState>,
    SignedIn { customer, .. }: SignedIn,
    Path(id): Path<Id>,
) -> Answer<Order> {
    shop.store
        .order(id.get(), customer.id)
        .await?
        .map(Json)
        .ok_or(Failure::NotFound)
}

pub async fn counters(State(shop): State<AppState>) -> Json<Counters> {
    let (postgres, memcached) = (shop.store.counters(), shop.cache.counters());
    Json(Counters {
        postgres,
        memcached,
        busy_ns: [],
    })
}

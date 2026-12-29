//! The contract's failures.

use axum::{
    Json,
    extract::rejection::{JsonRejection, PathRejection, QueryRejection},
    http::{HeaderValue, StatusCode, header::WWW_AUTHENTICATE},
    response::{IntoResponse, Response},
};
use serde::Serialize;

#[derive(Clone, Copy, Debug)]
pub enum Failure {
    BadRequest,
    NotSignedIn,
    WrongEmailOrPassword,
    NotFound,
    NotAvailable,
    TooLarge,
    Busy,
}

#[derive(Serialize)]
struct Body {
    error: &'static str,
}

impl IntoResponse for Failure {
    fn into_response(self) -> Response {
        let (status, error) = match self {
            Failure::BadRequest => (StatusCode::BAD_REQUEST, "bad_request"),
            Failure::NotSignedIn => (StatusCode::UNAUTHORIZED, "not_signed_in"),
            Failure::WrongEmailOrPassword => (StatusCode::UNAUTHORIZED, "wrong_email_or_password"),
            Failure::NotFound => (StatusCode::NOT_FOUND, "not_found"),
            Failure::NotAvailable => (StatusCode::CONFLICT, "not_available"),
            Failure::TooLarge => (StatusCode::PAYLOAD_TOO_LARGE, "too_large"),
            Failure::Busy => (StatusCode::SERVICE_UNAVAILABLE, "busy"),
        };
        let mut response = (status, Json(Body { error })).into_response();
        if let Failure::NotSignedIn = self {
            response
                .headers_mut()
                .insert(WWW_AUTHENTICATE, HeaderValue::from_static("Bearer"));
        }
        response
    }
}

impl From<JsonRejection> for Failure {
    fn from(rejection: JsonRejection) -> Self {
        match rejection.status() {
            StatusCode::PAYLOAD_TOO_LARGE => Failure::TooLarge,
            _ => Failure::BadRequest,
        }
    }
}

impl From<PathRejection> for Failure {
    fn from(_: PathRejection) -> Self {
        Failure::BadRequest
    }
}

impl From<QueryRejection> for Failure {
    fn from(_: QueryRejection) -> Self {
        Failure::BadRequest
    }
}

impl From<tokio_postgres::Error> for Failure {
    fn from(error: tokio_postgres::Error) -> Self {
        // That the connection is lost is told once, by the one who makes it again.
        if error.as_db_error().is_some() {
            tracing::error!("PostgreSQL refused a statement: {error:?}");
        }
        Failure::Busy
    }
}

impl From<deadpool_postgres::PoolError> for Failure {
    fn from(error: deadpool_postgres::PoolError) -> Self {
        tracing::warn!("no connection to PostgreSQL for a transaction: {error:?}");
        Failure::Busy
    }
}

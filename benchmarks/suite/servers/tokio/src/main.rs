//! The shop of benchmarks/suite/contract.md on Tokio: axum on hyper, tokio-postgres,
//! memcache-async, rustls, and quinn with h3.

mod cache;
mod calls;
mod models;
mod passwords;
mod sessions;
mod store;
mod techempower;

use std::{error::Error, net::SocketAddr, path::PathBuf};

use axum::{
    Router,
    extract::DefaultBodyLimit,
    routing::{get, post},
};
use clap::Parser;
use shop::{
    error, processors,
    serve::{self, Settings},
};
use tokio::runtime;

use crate::{cache::Cache, error::Failure, passwords::Passwords, store::Store};

#[global_allocator]
static ALLOCATOR: mimalloc::MiMalloc = mimalloc::MiMalloc;

const LARGEST_BODY: usize = 16 * 1024;

#[derive(Parser)]
struct Options {
    /// HTTP/1.1
    #[arg(long)]
    listen: SocketAddr,
    /// HTTP/2 without TLS, from clients that know that it is there
    #[arg(long)]
    listen_h2c: Option<SocketAddr>,
    /// HTTP/1.1 and HTTP/2 by TLS, and HTTP/3 at the UDP port of the same number
    #[arg(long, requires_all = ["certificate", "key"])]
    listen_tls: Option<SocketAddr>,
    /// PEM
    #[arg(long)]
    certificate: Option<PathBuf>,
    /// PEM
    #[arg(long)]
    key: Option<PathBuf>,
    #[arg(long)]
    postgres: SocketAddr,
    #[arg(long)]
    memcached: SocketAddr,
    /// The most connections to PostgreSQL
    #[arg(long, default_value_t = 100, value_parser = clap::value_parser!(u16).range(2..))]
    connections: u16,
    /// How many of these are lent to one who writes at a time; the others are shared by all who
    /// read. A quarter when it is not said
    #[arg(long, value_parser = clap::value_parser!(u16).range(1..))]
    lent: Option<u16>,
    /// One thread for all connections, instead of one for each processor. For a server that has
    /// one processor
    #[arg(long)]
    current_thread: bool,
    /// The answers to pipelined requests of HTTP/1.1 leave together. hyper calls this
    /// experimental, so it is for TechEmpower's /plaintext alone
    #[arg(long)]
    pipeline_flush: bool,
}

pub struct Shop {
    store: Store,
    cache: Cache,
    passwords: Passwords,
    worlds: techempower::CachedWorlds,
}

/// It lives as long as the program, so no request counts references to it.
pub type AppState = &'static Shop;

fn router(shop: AppState) -> Router {
    Router::new()
        .route("/login", post(calls::login))
        .route("/logout", post(calls::logout))
        .route("/me", get(calls::me))
        .route("/products", get(calls::products))
        .route("/products/{id}", get(calls::product))
        .route("/orders", get(calls::orders).post(calls::place_order))
        .route("/orders/{id}", get(calls::order))
        .route("/counters", get(calls::counters))
        .merge(techempower::router())
        .fallback(async || Failure::NotFound)
        .layer(DefaultBodyLimit::max(LARGEST_BODY))
        .with_state(shop)
}

fn main() -> Result<(), Box<dyn Error>> {
    tracing_subscriber::fmt()
        .with_max_level(tracing::Level::WARN)
        .init();
    let options = Options::parse();
    let mut runtime = if options.current_thread {
        runtime::Builder::new_current_thread()
    } else {
        runtime::Builder::new_multi_thread() // as #[tokio::main] has it
    };
    runtime
        .worker_threads(processors::given()?)
        .enable_all()
        .build()?
        .block_on(serve(options))
}

async fn serve(options: Options) -> Result<(), Box<dyn Error>> {
    // Each connection is a file, and the usual limit of 1,024 is meant for programs that use
    // select().
    #[cfg(unix)]
    rlimit::increase_nofile_limit(u64::MAX)?;

    let lent = options.lent.unwrap_or((options.connections / 4).max(1));
    let Some(shared @ 1..) = options.connections.checked_sub(lent) else {
        return Err("--lent leaves no connection for those who read".into());
    };

    let shop: AppState = Box::leak(Box::new(Shop {
        store: Store::new(options.postgres, shared.into(), lent.into()).await?,
        cache: Cache::new(options.memcached)?,
        passwords: Passwords::new()?,
        worlds: techempower::CachedWorlds::new(),
    }));
    let settings = Settings {
        pipeline_flush: options.pipeline_flush,
        ..Settings::default()
    };
    let server = serve::Server::new(router(shop), settings);

    server.http1(options.listen).await?;
    if let Some(address) = options.listen_h2c {
        server.h2c(address).await?;
    }
    if let (Some(address), Some(certificate), Some(key)) =
        (options.listen_tls, options.certificate, options.key)
    {
        let tls = serve::tls(&certificate, &key)?;
        server.http3(address, tls.clone())?;
        server.tls(address, tls).await?;
    }

    serve::told_to_stop().await?;
    server.stop().await;
    Ok(())
}

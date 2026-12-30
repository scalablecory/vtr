//! TechEmpower's tests (benchmarks/suite/techempower.md) as the project's own entry of axum has
//! them: `frameworks/Rust/axum` of TechEmpower/FrameworkBenchmarks at
//! 57d92fbec6f8fd7431bc77326dd0484e60c96e20, its programs `axum`, `axum-pg` and, for
//! /cached-queries, `axum-sqlx`. What follows it closely, templates/fortunes.html.hbs among it,
//! is under that project's licence: servers/LICENSES.md.
//!
//! As there, each processor has a thread with a runtime, listeners and connections to PostgreSQL
//! of its own, and the system shares out what connects. Windows cannot do that for one port, so
//! there it is one runtime with Tokio's usual threads.

mod calls;
mod database;

use std::{error::Error, net::SocketAddr, path::PathBuf, process, thread};

use axum::{
    Router,
    http::{HeaderValue, header::SERVER},
    routing::get,
};
use clap::Parser;
use rustls::ServerConfig;
use shop::{
    error::Failure,
    processors,
    serve::{self, Settings},
};
use tokio::{runtime, sync::Barrier};
use tokio_postgres::Config;
use tower_http::set_header::SetResponseHeaderLayer;

use crate::database::{CachedWorlds, Connections};

#[global_allocator]
static ALLOCATOR: mimalloc::MiMalloc = mimalloc::MiMalloc;

const RUNTIME_FOR_EACH_THREAD: bool = cfg!(unix);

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
    /// Not used: these tests have no memcached. It is here for who starts all servers alike
    #[arg(long)]
    memcached: Option<SocketAddr>,
    /// To PostgreSQL, one for each processor when it is not said, and no fewer but on Windows
    #[arg(long)]
    connections: Option<usize>,
}

/// What a runtime's requests need. It lives as long as the program.
pub struct App {
    pub connections: Connections,
    pub worlds: &'static CachedWorlds,
}

pub type AppState = &'static App;

fn router(app: AppState) -> Router {
    Router::new()
        .route("/plaintext", get(calls::plaintext))
        .route("/json", get(calls::json))
        .route("/db", get(calls::db))
        .route("/queries", get(calls::queries))
        .route("/updates", get(calls::updates))
        .route("/cached-queries", get(calls::cached_queries))
        .route("/fortunes", get(calls::fortunes))
        .fallback(async || Failure::NotFound)
        .layer(SetResponseHeaderLayer::overriding(
            SERVER,
            HeaderValue::from_static("Axum"),
        ))
        .with_state(app)
}

fn main() -> Result<(), Box<dyn Error>> {
    tracing_subscriber::fmt()
        .with_max_level(tracing::Level::WARN)
        .init();
    let options = Options::parse();
    // Each connection is a file, and the usual limit of 1,024 is meant for programs that use
    // select().
    #[cfg(unix)]
    rlimit::increase_nofile_limit(u64::MAX)?;

    let processors = processors::given()?;
    let connections = options.connections.unwrap_or(processors);
    let runtimes = if RUNTIME_FOR_EACH_THREAD {
        processors
    } else {
        1
    };
    if connections < runtimes {
        return Err(format!("--connections is less than the {runtimes} processors").into());
    }
    let mut database = Config::new();
    database
        .host(options.postgres.ip().to_string())
        .port(options.postgres.port())
        .user("shop")
        .password("shop")
        .dbname("shop")
        .connect_timeout(database::CONNECT_PATIENCE);
    let tls = match (options.listen_tls, options.certificate, options.key) {
        (Some(address), Some(certificate), Some(key)) => {
            Some((address, serve::tls(&certificate, &key)?))
        }
        _ => None,
    };
    let worlds = one_thread()?.block_on(CachedWorlds::filled(&database))?;
    let plan = Plan {
        http1: options.listen,
        h2c: options.listen_h2c,
        tls,
        database,
        worlds: Box::leak(Box::new(worlds)),
        all_have_http3: Barrier::new(runtimes),
    };

    if !RUNTIME_FOR_EACH_THREAD {
        return runtime::Builder::new_multi_thread()
            .worker_threads(processors)
            .enable_all()
            .build()?
            .block_on(plan.run(connections));
    }
    thread::scope(|all| {
        for n in 0..processors {
            let share = connections / processors + usize::from(n < connections % processors);
            let plan = &plan;
            all.spawn(move || {
                let ended = one_thread()
                    .map_err(Into::into)
                    .and_then(|runtime| runtime.block_on(plan.run(share)));
                // The others would go on, and the server would be less than it was told to be.
                if let Err(why) = ended {
                    eprintln!("Error: {why:?}");
                    process::exit(1);
                }
            });
        }
    });
    Ok(())
}

fn one_thread() -> std::io::Result<runtime::Runtime> {
    runtime::Builder::new_current_thread().enable_all().build()
}

/// What every runtime does.
struct Plan {
    http1: SocketAddr,
    h2c: Option<SocketAddr>,
    tls: Option<(SocketAddr, ServerConfig)>,
    database: Config,
    worlds: &'static CachedWorlds,
    all_have_http3: Barrier,
}

impl Plan {
    /// Until the program is told to stop.
    async fn run(&self, connections: usize) -> Result<(), Box<dyn Error>> {
        let app: AppState = Box::leak(Box::new(App {
            connections: Connections::open(&self.database, connections).await?,
            worlds: self.worlds,
        }));
        let settings = Settings {
            pipeline_flush: true,
            reuse_port: RUNTIME_FOR_EACH_THREAD,
        };
        let server = serve::Server::new(router(app), settings);
        if let Some((address, tls)) = &self.tls {
            server.http3(*address, tls.clone())?;
        }
        // With each socket for HTTP/3 that comes the system chooses among them anew, so a
        // handshake that has begun would go to another thread, and get no answer. So all are there
        // before the first port of TCP, by which a client sees that the server is.
        self.all_have_http3.wait().await;
        server.http1(self.http1).await?;
        if let Some(address) = self.h2c {
            server.h2c(address).await?;
        }
        if let Some((address, tls)) = &self.tls {
            server.tls(*address, tls.clone()).await?;
        }
        serve::told_to_stop().await?;
        server.stop().await;
        Ok(())
    }
}

//! The router on its ports: HTTP/1.1 and HTTP/2 by hyper here, HTTP/3 in http3.rs.

use std::{error::Error, io, net::SocketAddr, path::Path, pin::pin, sync::Arc, time::Duration};

use axum::{
    Router,
    http::{HeaderValue, header::ALT_SVC},
    middleware::map_response,
    response::Response,
    serve::Listener,
};
use hyper_util::{
    rt::{TokioExecutor, TokioIo, TokioTimer},
    server::conn::auto::Builder,
    service::TowerToHyperService,
};
use rustls::{
    CipherSuite, NamedGroup, ServerConfig,
    crypto::aws_lc_rs::{Ticketer, default_provider},
    pki_types::{CertificateDer, PrivateKeyDer, pem::PemObject},
    version::TLS13,
};
use socket2::{Domain, Socket, Type};
use tokio::{
    io::{AsyncRead, AsyncWrite},
    net::TcpListener,
    select,
    time::timeout,
};
use tokio_rustls::TlsAcceptor;
use tokio_util::{sync::CancellationToken, task::TaskTracker};

use crate::http3;

const HANDSHAKE_PATIENCE: Duration = Duration::from_secs(10);
/// How long a connection of HTTP/1.1 or HTTP/3 may be idle, or one of HTTP/1.1 take to send the
/// head of a request.
pub const IDLE_PATIENCE: Duration = Duration::from_secs(120);
/// Of HTTP/2 and HTTP/3, on one connection.
pub const MOST_STREAMS: u32 = 100;
pub const LARGEST_HEAD: u32 = 32 * 1024;
/// Connections that wait to be accepted. `TcpListener::bind` has 128, less than come at once.
/// Windows takes more than 200 only by winsock's SOMAXCONN_HINT, which is the negative number.
const BACKLOG: i32 = if cfg!(windows) { -4096 } else { 4096 };
const STOP_PATIENCE: Duration = Duration::from_secs(10);

#[derive(Clone, Copy)]
enum Version {
    Http1,
    Http2,
}

#[derive(Clone)]
enum Ways {
    Plain(Version),
    Tls(TlsAcceptor),
}

/// What a program chooses for itself.
#[derive(Clone, Copy, Default)]
pub struct Settings {
    /// The answers to pipelined requests of HTTP/1.1 leave together. hyper calls it experimental.
    pub pipeline_flush: bool,
    /// Other servers of this program listen at the same ports, and the system chooses one for each
    /// connection, by the addresses and ports of both ends. A connection of HTTP/3 whose client
    /// gets another address on its way is lost then. Not on Windows.
    pub reuse_port: bool,
}

#[derive(Clone)]
pub struct Server {
    pub app: Router,
    /// The tasks of connections.
    pub running: TaskTracker,
    pub stopping: CancellationToken,
    pub settings: Settings,
}

/// The contract's TLS. Servers that share their ports share this too, or one could not read the
/// session that a client has from another.
pub fn tls(certificate: &Path, key: &Path) -> Result<ServerConfig, Box<dyn Error>> {
    let chain = CertificateDer::pem_file_iter(certificate)?.collect::<Result<Vec<_>, _>>()?;
    // One cipher and one key exchange, so that each server does the same work for a connection
    // and a record.
    let mut crypto = default_provider();
    crypto
        .cipher_suites
        .retain(|suite| suite.suite() == CipherSuite::TLS13_AES_128_GCM_SHA256);
    crypto
        .kx_groups
        .retain(|group| group.name() == NamedGroup::X25519);
    let mut config = ServerConfig::builder_with_provider(Arc::new(crypto))
        .with_protocol_versions(&[&TLS13])?
        .with_no_client_auth()
        .with_single_cert(chain, PrivateKeyDer::from_pem_file(key)?)?;
    // The client keeps its session. rustls by itself remembers the last 256 here.
    config.ticketer = Ticketer::new()?;
    Ok(config)
}

impl Server {
    pub fn new(app: Router, settings: Settings) -> Self {
        Self {
            app,
            settings,
            running: TaskTracker::new(),
            stopping: CancellationToken::new(),
        }
    }

    pub async fn http1(&self, address: SocketAddr) -> io::Result<()> {
        self.clone()
            .listen(address, Ways::Plain(Version::Http1))
            .await
    }

    pub async fn h2c(&self, address: SocketAddr) -> io::Result<()> {
        self.clone()
            .listen(address, Ways::Plain(Version::Http2))
            .await
    }

    /// By UDP. What `tls` answers tells its clients that this is there, so it comes first.
    pub fn http3(
        &self,
        address: SocketAddr,
        mut config: ServerConfig,
    ) -> Result<(), Box<dyn Error>> {
        config.alpn_protocols = vec![b"h3".to_vec()];
        http3::listen(address, config, self.clone())
    }

    /// HTTP/1.1 and HTTP/2 by TCP.
    pub async fn tls(
        &self,
        address: SocketAddr,
        mut config: ServerConfig,
    ) -> Result<(), Box<dyn Error>> {
        config.alpn_protocols = vec![b"h2".to_vec(), b"http/1.1".to_vec()];
        let ways = Ways::Tls(TlsAcceptor::from(Arc::new(config)));
        let mut server = self.clone();
        let there_is_http3 = HeaderValue::try_from(format!("h3=\":{}\"", address.port()))?;
        server.app = server
            .app
            .layer(map_response(move |mut response: Response| {
                response
                    .headers_mut()
                    .insert(ALT_SVC, there_is_http3.clone());
                async { response }
            }));
        server.listen(address, ways).await?;
        Ok(())
    }

    /// Ends the listeners, lets each connection finish what it has begun, and waits for that.
    pub async fn stop(self) {
        self.stopping.cancel();
        self.running.close();
        let _ = timeout(STOP_PATIENCE, self.running.wait()).await;
    }

    async fn listen(self, address: SocketAddr, ways: Ways) -> io::Result<()> {
        let socket = Socket::new(Domain::for_address(address), Type::STREAM, None)?;
        // As TcpListener::bind does: on Windows it would let another program take the port.
        #[cfg(unix)]
        {
            socket.set_reuse_address(true)?;
            socket.set_reuse_port(self.settings.reuse_port)?;
        }
        socket.set_nonblocking(true)?;
        socket.bind(&address.into())?;
        socket.listen(BACKLOG)?;
        let mut listener = TcpListener::from_std(socket.into())?;
        tokio::spawn(async move {
            loop {
                // axum's own accept, which goes on after an error such as too many open files.
                let (stream, _) = select! {
                    accepted = Listener::accept(&mut listener) => accepted,
                    () = self.stopping.cancelled() => return,
                };
                let _ = stream.set_nodelay(true);
                let (server, ways) = (self.clone(), ways.clone());
                self.running.spawn(async move {
                    match ways {
                        Ways::Plain(version) => server.speak(stream, version).await,
                        Ways::Tls(acceptor) => {
                            let handshake = timeout(HANDSHAKE_PATIENCE, acceptor.accept(stream));
                            let Ok(Ok(stream)) = handshake.await else {
                                return;
                            };
                            let version = match stream.get_ref().1.alpn_protocol() {
                                Some(b"h2") => Version::Http2,
                                _ => Version::Http1,
                            };
                            server.speak(stream, version).await;
                        }
                    }
                });
            }
        });
        Ok(())
    }

    /// One connection to its end.
    async fn speak(
        self,
        stream: impl AsyncRead + AsyncWrite + Unpin + Send + 'static,
        version: Version,
    ) {
        let mut http = Builder::new(TokioExecutor::new());
        http.http1()
            .timer(TokioTimer::new())
            .pipeline_flush(self.settings.pipeline_flush)
            .header_read_timeout(IDLE_PATIENCE);
        http.http2()
            .timer(TokioTimer::new())
            .max_concurrent_streams(MOST_STREAMS)
            .max_header_list_size(LARGEST_HEAD);
        let http = match version {
            Version::Http1 => http.http1_only(),
            Version::Http2 => http.http2_only(),
        };
        let connection =
            http.serve_connection(TokioIo::new(stream), TowerToHyperService::new(self.app));
        let mut connection = pin!(connection);
        // Its own, since each wake takes the token's lock.
        let told_to_stop = self.stopping.child_token();
        // What ends a connection early is its client's affair.
        select! {
            _ = connection.as_mut() => {}
            () = told_to_stop.cancelled() => {
                connection.as_mut().graceful_shutdown();
                let _ = connection.await;
            }
        }
    }
}

/// Returns at Ctrl+C, and at SIGTERM or its like on Windows, Ctrl+Break.
pub async fn told_to_stop() -> io::Result<()> {
    #[cfg(unix)]
    let mut other = tokio::signal::unix::signal(tokio::signal::unix::SignalKind::terminate())?;
    #[cfg(windows)]
    let mut other = tokio::signal::windows::ctrl_break()?;
    select! {
        stop = tokio::signal::ctrl_c() => stop,
        _ = other.recv() => Ok(()),
    }
}

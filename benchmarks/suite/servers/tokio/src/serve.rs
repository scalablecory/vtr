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
    ServerConfig,
    crypto::aws_lc_rs::default_provider,
    pki_types::{CertificateDer, PrivateKeyDer, pem::PemObject},
    version::TLS13,
};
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
/// How long an HTTP/1.1 connection may be idle, or take to send the head of a request.
const HEAD_PATIENCE: Duration = Duration::from_secs(120);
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

#[derive(Clone)]
pub struct Server {
    pub app: Router,
    /// The tasks of connections, and of requests over HTTP/3.
    pub running: TaskTracker,
    pub stopping: CancellationToken,
}

impl Server {
    pub fn new(app: Router) -> Self {
        Self {
            app,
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

    /// HTTP/1.1 and HTTP/2 by TCP, HTTP/3 by UDP.
    pub async fn tls(
        &self,
        address: SocketAddr,
        certificate: &Path,
        key: &Path,
    ) -> Result<(), Box<dyn Error>> {
        let chain = CertificateDer::pem_file_iter(certificate)?.collect::<Result<Vec<_>, _>>()?;
        let mut config = ServerConfig::builder_with_provider(Arc::new(default_provider()))
            .with_protocol_versions(&[&TLS13])?
            .with_no_client_auth()
            .with_single_cert(chain, PrivateKeyDer::from_pem_file(key)?)?;

        config.alpn_protocols = vec![b"h3".to_vec()];
        http3::listen(address, config.clone(), self.clone())?;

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
        let mut listener = TcpListener::bind(address).await?;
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
            .header_read_timeout(HEAD_PATIENCE);
        http.http2().timer(TokioTimer::new());
        let http = match version {
            Version::Http1 => http.http1_only(),
            Version::Http2 => http.http2_only(),
        };
        let connection =
            http.serve_connection(TokioIo::new(stream), TowerToHyperService::new(self.app));
        let mut connection = pin!(connection);
        // What ends a connection early is its client's affair.
        select! {
            _ = connection.as_mut() => {}
            () = self.stopping.cancelled() => {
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

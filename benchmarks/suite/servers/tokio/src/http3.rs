//! HTTP/3: h3 on quinn, in front of the same router. What hyper does for the other two versions, a
//! task for each request and the date of its answer, is done here.

use std::{
    error::Error,
    net::SocketAddr,
    pin::Pin,
    sync::Arc,
    task::{Context, Poll, ready},
    time::SystemTime,
};

use axum::{
    Router,
    body::{Body, HttpBody},
    http::{HeaderValue, Response, header::DATE},
};
use bytes::{Buf, Bytes};
use h3::{
    error::{Code, StreamError},
    server::{Connection, RequestResolver, RequestStream},
};
use h3_quinn::RecvStream;
use http_body::Frame;
use http_body_util::BodyExt;
use quinn::{Endpoint, Incoming, crypto::rustls::QuicServerConfig};
use tokio::select;
use tower::ServiceExt;

use crate::serve::Server;

type Failed = Box<dyn Error + Send + Sync>;

/// `tls` offers h3 alone.
pub fn listen(
    address: SocketAddr,
    tls: rustls::ServerConfig,
    server: Server,
) -> Result<(), Box<dyn Error>> {
    let crypto = Arc::new(QuicServerConfig::try_from(tls)?);
    let endpoint = Endpoint::server(quinn::ServerConfig::with_crypto(crypto), address)?;
    tokio::spawn(async move {
        loop {
            let incoming = select! {
                Some(incoming) = endpoint.accept() => incoming,
                () = server.stopping.cancelled() => return endpoint.wait_idle().await,
            };
            // What ends a connection early is its client's affair.
            let connection = server.clone();
            server
                .running
                .spawn(async move { connection.speak_http3(incoming).await });
        }
    });
    Ok(())
}

impl Server {
    async fn speak_http3(self, incoming: Incoming) -> Result<(), Failed> {
        let connection = h3_quinn::Connection::new(incoming.await?);
        let mut connection = Connection::new(connection).await?;
        let mut stopping = false;
        loop {
            let next = select! {
                next = connection.accept() => next?,
                () = self.stopping.cancelled(), if !stopping => {
                    stopping = true;
                    connection.shutdown(0).await?;
                    continue;
                }
            };
            let Some(request) = next else { return Ok(()) };
            self.running.spawn(answer(request, self.app.clone()));
        }
    }
}

async fn answer(
    request: RequestResolver<h3_quinn::Connection, Bytes>,
    app: Router,
) -> Result<(), Failed> {
    let (request, stream) = request.resolve_request().await?;
    let (mut send, receive) = stream.split();
    let Ok(response) = app
        .oneshot(request.map(|()| Body::new(RequestBody(receive))))
        .await;

    let (mut head, mut body) = response.into_parts();
    let date = httpdate::fmt_http_date(SystemTime::now());
    head.headers.insert(DATE, HeaderValue::try_from(date)?);
    send.send_response(Response::from_parts(head, ())).await?;
    while let Some(frame) = body.frame().await {
        if let Ok(data) = frame?.into_data() {
            send.send_data(data).await?;
        }
    }
    Ok(send.finish().await?)
}

struct RequestBody(RequestStream<RecvStream, Bytes>);

/// The router has its answer, and what it has not read is not wanted: to the client that is no
/// error (RFC 9114 4.1). quinn alone would say 0, which is no code of HTTP/3.
impl Drop for RequestBody {
    fn drop(&mut self) {
        self.0.stop_sending(Code::H3_NO_ERROR);
    }
}

impl HttpBody for RequestBody {
    type Data = Bytes;
    type Error = StreamError;

    fn poll_frame(
        mut self: Pin<&mut Self>,
        context: &mut Context,
    ) -> Poll<Option<Result<Frame<Bytes>, StreamError>>> {
        let data = ready!(self.0.poll_recv_data(context)).transpose();
        Poll::Ready(
            data.map(|data| data.map(|mut data| Frame::data(data.copy_to_bytes(data.remaining())))),
        )
    }
}

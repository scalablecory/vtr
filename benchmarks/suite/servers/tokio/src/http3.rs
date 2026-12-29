//! HTTP/3: h3 on quinn, in front of the same router. What hyper does for the other two versions, a
//! task for each request and the date of its answer, is done here.

use std::{
    error::Error,
    net::SocketAddr,
    pin::{Pin, pin},
    sync::Arc,
    task::{Context, Poll, ready},
    time::{Duration, SystemTime},
};

use axum::{
    Router,
    body::{Body, HttpBody},
    http::{HeaderValue, Response, header::DATE},
};
use bytes::{Buf, Bytes};
use futures::poll;
use h3::{
    error::{Code, StreamError},
    server::{RequestResolver, RequestStream},
};
use h3_quinn::RecvStream;
use http_body::Frame;
use http_body_util::BodyExt;
use quinn::{
    Endpoint, EndpointConfig, Incoming, TokioRuntime, TransportConfig,
    crypto::rustls::QuicServerConfig,
};
use socket2::{Domain, Socket, Type};
use tokio::{select, time::timeout};
use tokio_util::task::TaskTracker;
use tower::ServiceExt;

use crate::serve::{IDLE_PATIENCE, LARGEST_HEAD, MOST_STREAMS, Server};

/// All connections share one socket, and one task receives from it.
const RECEIVE_BUFFER: usize = 4 << 20;
/// How long the last answers of a connection have to arrive when the server stops.
const LAST_ANSWERS: Duration = Duration::from_secs(1);

type Failed = Box<dyn Error + Send + Sync>;

/// `tls` offers h3 alone.
pub fn listen(
    address: SocketAddr,
    tls: rustls::ServerConfig,
    server: Server,
) -> Result<(), Box<dyn Error>> {
    let mut transport = TransportConfig::default();
    transport
        .max_concurrent_bidi_streams(MOST_STREAMS.into())
        .max_idle_timeout(Some(IDLE_PATIENCE.try_into()?));
    let crypto = Arc::new(QuicServerConfig::try_from(tls)?);
    let mut config = quinn::ServerConfig::with_crypto(crypto);
    config.transport_config(Arc::new(transport));

    let socket = Socket::new(Domain::for_address(address), Type::DGRAM, None)?;
    socket.set_recv_buffer_size(RECEIVE_BUFFER)?; // the system may give less
    #[cfg(unix)]
    socket.set_reuse_port(server.settings.reuse_port)?;
    socket.bind(&address.into())?;
    let endpoint = Endpoint::new(
        EndpointConfig::default(),
        Some(config),
        socket.into(),
        Arc::new(TokioRuntime),
    )?;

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
        let told_to_stop = self.stopping.child_token();
        let connection = h3_quinn::Connection::new(incoming.await?);
        let mut connection = h3::server::builder()
            .max_field_section_size(LARGEST_HEAD.into())
            .build(connection)
            .await?;
        let requests = TaskTracker::new();
        loop {
            let next = select! {
                next = connection.accept() => next?,
                () = told_to_stop.cancelled() => break,
            };
            let Some(request) = next else { return Ok(()) };
            requests.spawn(answer(request, self.app.clone()));
        }
        connection.shutdown(0).await?;
        requests.close();
        requests.wait().await;
        // What was sent last is not kept once the connection is dropped, and a client that has
        // it may stay for long.
        let _ = timeout(LAST_ANSWERS, connection.accept()).await;
        Ok(())
    }
}

async fn answer(
    request: RequestResolver<h3_quinn::Connection, Bytes>,
    app: Router,
) -> Result<(), Failed> {
    let (request, stream) = request.resolve_request().await?;
    let (mut send, receive) = stream.split();
    let body = body_of(receive).await?;
    let Ok(response) = app.oneshot(request.map(|()| body)).await;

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

/// Most requests have none, and their end is there with their head.
async fn body_of(mut stream: RequestStream<RecvStream, Bytes>) -> Result<Body, StreamError> {
    let first = match poll!(pin!(stream.recv_data())) {
        Poll::Ready(first) => match first? {
            Some(mut data) => Some(data.copy_to_bytes(data.remaining())),
            None => return Ok(Body::empty()),
        },
        Poll::Pending => None,
    };
    Ok(Body::new(RequestBody {
        first,
        stream: Some(stream),
    }))
}

struct RequestBody {
    first: Option<Bytes>,
    /// None after its end.
    stream: Option<RequestStream<RecvStream, Bytes>>,
}

/// The router has its answer, and what it has not read is not wanted: to the client that is no
/// error (RFC 9114 4.1). quinn alone would say 0, which is no code of HTTP/3.
impl Drop for RequestBody {
    fn drop(&mut self) {
        if let Some(mut stream) = self.stream.take() {
            tokio::spawn(async move {
                if let Ok(Some(_)) = stream.recv_data().await {
                    stream.stop_sending(Code::H3_NO_ERROR);
                }
            });
        }
    }
}

impl HttpBody for RequestBody {
    type Data = Bytes;
    type Error = StreamError;

    fn poll_frame(
        mut self: Pin<&mut Self>,
        context: &mut Context,
    ) -> Poll<Option<Result<Frame<Bytes>, StreamError>>> {
        if let Some(first) = self.first.take() {
            return Poll::Ready(Some(Ok(Frame::data(first))));
        }
        let Some(stream) = &mut self.stream else {
            return Poll::Ready(None);
        };
        let data = ready!(stream.poll_recv_data(context)).transpose();
        let data =
            data.map(|data| data.map(|mut data| Frame::data(data.copy_to_bytes(data.remaining()))));
        if !matches!(data, Some(Ok(_))) {
            self.stream = None;
        }
        Poll::Ready(data)
    }
}

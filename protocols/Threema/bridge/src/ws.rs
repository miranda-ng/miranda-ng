// SPDX-License-Identifier: AGPL-3.0-only
// Copyright © 2026 Miranda NG team
// AI-assisted (Claude, Anthropic). Based on libthreema (Threema GmbH, AGPL-3.0-only).
//
// Thin WebSocket wrapper (rendezvous relay and mediator), modelled on the libthreema examples.

use anyhow::{Context as _, anyhow, bail};
use futures_util::{SinkExt as _, TryStreamExt as _};
use tokio::net::TcpStream;
use tokio_tungstenite::{
    MaybeTlsStream, WebSocketStream, connect_async,
    tungstenite::{
        http::StatusCode,
        protocol::{CloseFrame, Message, frame::coding::CloseCode},
    },
};

pub struct Ws {
    stream: WebSocketStream<MaybeTlsStream<TcpStream>>,
}

impl Ws {
    pub async fn connect(url: &str) -> anyhow::Result<Self> {
        let (stream, response) = connect_async(url)
            .await
            .context("WebSocket connection failed")?;
        if response.status() != StatusCode::SWITCHING_PROTOCOLS {
            bail!("Unexpected HTTP status during WebSocket upgrade: {}", response.status());
        }
        Ok(Self { stream })
    }

    pub async fn send(&mut self, data: Vec<u8>) -> anyhow::Result<()> {
        self.stream.send(Message::Binary(data.into())).await?;
        Ok(())
    }

    /// Returns the next binary datagram. Ping/pong are handled internally.
    ///
    /// Cancel-safe (`tokio::select!`): only the stream is awaited; a datagram that has already
    /// been read is not lost because the return value follows immediately.
    pub async fn receive(&mut self) -> anyhow::Result<Vec<u8>> {
        loop {
            let message = self
                .stream
                .try_next()
                .await?
                .ok_or_else(|| anyhow!("WebSocket closed"))?;
            match message {
                Message::Binary(bytes) => return Ok(bytes.to_vec()),
                Message::Ping(bytes) => self.stream.send(Message::Pong(bytes)).await?,
                Message::Pong(_) | Message::Frame(_) => {},
                Message::Text(text) => bail!("Unexpected text message: {}", text.as_str()),
                Message::Close(frame) => bail!("WebSocket closed by server: {frame:?}"),
            }
        }
    }

    pub async fn close(mut self) {
        let _ = self
            .stream
            .close(Some(CloseFrame {
                code: CloseCode::Normal,
                reason: "Bye".into(),
            }))
            .await;
    }
}

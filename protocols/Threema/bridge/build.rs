// SPDX-License-Identifier: AGPL-3.0-only
// Copyright © 2026 Miranda NG team
// AI-assisted (Claude, Anthropic). Based on libthreema (Threema GmbH, AGPL-3.0-only).
//
// libthreema does not compile the protobuf definitions for the device join (md-d2d-join.proto)
// and the linking URL (url-payloads.proto). We generate them here ourselves and refer to the
// libthreema types for shared packages.

use std::io::Result;

fn main() -> Result<()> {
    let proto_dir = "../libthreema/threema-protocols/src";
    println!("cargo:rerun-if-changed={proto_dir}/md-d2d-join.proto");
    println!("cargo:rerun-if-changed={proto_dir}/url-payloads.proto");

    prost_build::Config::new()
        .extern_path(".common", "::libthreema::protobuf::common")
        .extern_path(".d2d_sync", "::libthreema::protobuf::d2d_sync")
        .extern_path(".d2d_rendezvous", "::libthreema::protobuf::d2d_rendezvous")
        .compile_protos(
            &[
                format!("{proto_dir}/md-d2d-join.proto"),
                format!("{proto_dir}/url-payloads.proto"),
            ],
            &[proto_dir],
        )
}

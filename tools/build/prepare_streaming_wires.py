#!/usr/bin/env python3
"""Stage pinned wire crates with connected sockets and bounded control reads."""
from pathlib import Path
import tomllib

ROOT = Path(__file__).resolve().parents[2]


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.is_file() or path.read_text() != text:
        path.write_text(text)


def main():
    for variant, revision in (('20', 'alvr20'), ('18', 'alxr18')):
        repository = ROOT / '.cache/deps' / revision
        source = repository / 'alvr/sockets'
        output = ROOT / '.cache/stage' / ('wire' + variant)
        cargo = (source / 'Cargo.toml').read_text()
        if variant == '20':
            workspace = tomllib.loads((repository / 'Cargo.toml').read_text())['workspace']['package']
            for field in ('version', 'edition', 'rust-version', 'license'):
                cargo = cargo.replace('\n' + field + '.workspace = true', '\n' + field + ' = "' + workspace[field] + '"')
            cargo = cargo.replace('authors.workspace = true', 'authors = ["alvr-org"]')
            cargo = cargo.replace('alvr_common.workspace = true', 'alvr_common = { path = "../../deps/alvr20/alvr/common" }')
            cargo = cargo.replace('alvr_session.workspace = true', 'alvr_session = { path = "../../deps/alvr20/alvr/session" }')
            constructor = '''    pub fn from_stream(inner: std::net::TcpStream) -> std::io::Result<Self> {
        inner.set_nodelay(true)?;
        Ok(Self { inner })
    }
'''
        else:
            cargo = cargo.replace('path = "../common"', 'path = "../../deps/alxr18/alvr/common"')
            cargo = cargo.replace('path = "../session"', 'path = "../../deps/alxr18/alvr/session"')
            constructor = '''    pub fn from_stream(inner: std::net::TcpStream) -> std::io::Result<Self> {
        inner.set_nonblocking(true)?;
        let inner = tokio::net::TcpStream::from_std(inner)?;
        inner.set_nodelay(true)?;
        Ok(Self { inner: Framed::new(inner, Ldc::new()) })
    }
'''
        write(output / 'Cargo.toml', cargo + '\n[workspace]\n')
        marker = 'impl ProtoControlSocket {\n'
        for file in (source / 'src').rglob('*'):
            if file.is_file():
                text = file.read_text()
                if file.name == 'control_socket.rs':
                    assert text.count(marker) == 1
                    text = text.replace(marker, marker + constructor, 1)
                    if variant == '20':
                        check = 'if count == FRAMED_PREFIX_LENGTH {'
                        assert text.count(check) == 1
                        text = text.replace(check, '''if count == 0 { alvr_common::con_bail!("Control peer closed"); }
            ''' + check)
                        check = 'if buffer.len() < packet_length {'
                        assert text.count(check) == 1
                        text = text.replace(check, '''if packet_length > 1024 * 1024 {
            alvr_common::con_bail!("Control message too large");
        }
        ''' + check)
                        check = 'recv_state_mut.packet_cursor +=\n            socket.recv'
                        assert text.count(check) == 1
                        text = text.replace(check, 'let received = socket.recv')
                        check = 'if recv_state_mut.packet_cursor == recv_state_mut.packet_length {'
                        text = text.replace(check, '''if received == 0 { alvr_common::con_bail!("Partial control message"); }
        recv_state_mut.packet_cursor += received;
        ''' + check)
                if variant == '20' and file.relative_to(source).as_posix() == 'src/backend/tcp.rs':
                    for method in ('Read::read(self, buffer)', 'TcpStream::peek(self, buffer)'):
                        check = method + '.handle_try_again()'
                        assert text.count(check) == 1
                        text = text.replace(check, 'let n = ' + check + '''?;
        if n == 0 { alvr_common::con_bail!("Media peer closed"); }
        Ok(n)''')
                write(output / file.relative_to(source), text)
        write(output / 'LICENSE', (repository / 'LICENSE').read_text())
        print('wire' + variant + ': connected-socket constructor prepared')


if __name__ == '__main__':
    main()

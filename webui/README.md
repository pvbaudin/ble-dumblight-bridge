# Bridge web interface

`index.html` is the whole page: inline CSS and plain JavaScript, no build step. The firmware build gzips and embeds it.
The API it uses is described in `../docs/API.md`.

## Run it without a bridge

    node mock_server.mjs                     # http://127.0.0.1:8080, on a home network
    node mock_server.mjs --mode ap --empty   # first-run setup

Other options: `--port N`, `--hostile` (HTML in names), `--no-ws` (forces polling), `--models` (other kinds of light).

In the mock, the password `wrongpass` is refused, `Slow network` times out, unknown names are not found, and
`Hidden` works as a hidden network. Change its behaviour while it runs with a POST to `/__mock`:

    curl -d '{"dead":true}' http://127.0.0.1:8080/__mock     # stop answering (false to recover)
    curl -d '{"drop":true}' http://127.0.0.1:8080/__mock     # close live connections
    curl -d '{"latency":800}' http://127.0.0.1:8080/__mock
    curl -d '{"fail":{"path":"/state","http":503,"code":"offline"}}' http://127.0.0.1:8080/__mock

## Tests

Node 22 or later, from this directory:

    node --test

Browser tests drive an installed Chrome in headless mode with a temporary profile. Set `CHROME_PATH` if it is
somewhere unusual; without Chrome they are skipped. The pure functions live in the `<script id="logic">` block, which
`test/logic.test.mjs` loads on its own.

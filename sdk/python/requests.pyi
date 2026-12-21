"""HTTP and HTTPS requests (as MicroPython's requests package).

    import requests
    r = requests.get("https://api.example.com/data")
    if r.ok:
        print(r.json())
    requests.post("https://example.com/log", json={"t": 21.5})

Needs Wi-Fi (Network > Wi-Fi on the Cardputer). HTTPS certificates are checked
against ESP-IDF's certificate bundle. Redirects are followed. The whole reply is
read into memory, so keep replies small (a few KB).
"""


class Response:
    """The reply."""
    status_code: int   # 200 OK, 404 Not Found ...
    ok: bool           # status_code is 200..399
    content: bytes     # the body
    text: str          # the body as text (UTF-8)

    def json(self):
        """The body parsed as JSON (dict, list ...)."""

    def close(self) -> None:
        """Nothing to do: the connection is closed already."""


def get(url: str, data=None, *, json=None, headers: dict = None, timeout: float = 10) -> Response:
    """GET url. headers: extra request headers; timeout in seconds."""


def post(url: str, data=None, *, json=None, headers: dict = None, timeout: float = 10) -> Response:
    """POST data (str / bytes) or json (any value, sent as JSON with Content-Type application/json)."""


def put(url: str, data=None, *, json=None, headers: dict = None, timeout: float = 10) -> Response:
    """PUT, like post()."""


def patch(url: str, data=None, *, json=None, headers: dict = None, timeout: float = 10) -> Response:
    """PATCH, like post()."""


def delete(url: str, *, headers: dict = None, timeout: float = 10) -> Response:
    """DELETE url."""


def head(url: str, *, headers: dict = None, timeout: float = 10) -> Response:
    """HEAD url: status and headers only."""


def request(method: str, url: str, data=None, *, json=None, headers: dict = None, timeout: float = 10) -> Response:
    """Any of the above by name: request("GET", url)."""

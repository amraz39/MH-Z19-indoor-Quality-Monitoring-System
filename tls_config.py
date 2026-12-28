"""Read explicit dashboard TLS settings; never fall back to cleartext."""
import re

def parse_tls_config(text):
    def field(name):
        match = re.search(r'^\s*#\s*define\s+' + re.escape(name) + r'\s+(?:"([^"\r\n]+)"|([^\s/]+))', text, re.M)
        return (match.group(1) or match.group(2)) if match else None
    host = field('BLYNK_TLS_HOST')
    raw_port = field('BLYNK_TLS_PORT') or '9443'
    if not host or len(host) > 253 or not re.fullmatch(r'[A-Za-z0-9](?:[A-Za-z0-9.-]*[A-Za-z0-9])?', host):
        raise ValueError('BLYNK_TLS_HOST must be set to the certificate hostname in secrets.h')
    try:
        port = int(raw_port)
    except (ValueError,TypeError):
        raise ValueError('BLYNK_TLS_PORT must be a valid port')
    if not 1 <= port <= 65535:
        raise ValueError('BLYNK_TLS_PORT must be a valid port')
    return host, port


def safe_redirect(current_url, location, expected_host, expected_port):
    """Resolve a redirect only when it stays on the configured HTTPS origin."""
    from urllib.parse import urljoin, urlsplit
    if not location:
        raise ValueError('Redirect has no destination')
    target = urljoin(current_url, location)
    parsed = urlsplit(target)
    try:
        port = parsed.port or 443
    except ValueError:
        raise ValueError('Invalid redirect port')
    if (parsed.scheme.lower() != 'https' or parsed.hostname is None or
        parsed.hostname.lower() != expected_host.lower() or port != expected_port or
        parsed.username is not None or parsed.password is not None):
        raise ValueError('Redirect leaves the configured HTTPS server')
    return target

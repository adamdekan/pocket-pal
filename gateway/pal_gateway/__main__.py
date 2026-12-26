"""python -m pal_gateway setup|models|serve|voice|agent|status"""
import argparse

from .config import VOICES, Settings, home, secret


def main():
    p = argparse.ArgumentParser(prog="pal_gateway")
    c = p.add_subparsers(dest="cmd", required=True)
    s = c.add_parser("setup", help="certificates, device token and card files")
    s.add_argument("host", help="this machine's fixed address or name on your network, such as 192.168.1.20")
    s.add_argument("--port", type=int, default=8443)
    s.add_argument("--new-token", action="store_true", help="lock out the card in use")
    c.add_parser("models", help="download the speech models")
    c.add_parser("serve", help="run the gateway")
    v = c.add_parser("voice", help="switch the voice; a running gateway follows at once")
    v.add_argument("name", choices=VOICES)
    v.add_argument("--replies", action="store_true", help="for the answers, not the stories")
    g = c.add_parser("agent", help="switch who thinks")
    g.add_argument("name", choices=("claude", "local"))
    c.add_parser("status", help="what is set")
    a = p.parse_args()
    st = Settings()

    if a.cmd == "setup":
        from .setup import run
        run(home(), a.host, a.port, a.new_token)
    elif a.cmd == "models":
        from .models import fetch
        fetch(home())
    elif a.cmd == "serve":
        from .server import serve
        serve(st)
    elif a.cmd == "voice":
        use = "replies" if a.replies else "story"
        st.change(lambda d: d.setdefault("voice", {}).__setitem__(use, a.name))
        print(f"{use}: {a.name}")
        if a.name == "elevenlabs" and not secret(home(), "ELEVENLABS_API_KEY", "elevenlabs"):
            print("No ElevenLabs key yet: Kokoro speaks until there is one.")
    elif a.cmd == "agent":
        st.change(lambda d: d.__setitem__("agent", a.name))
        print(f"agent: {a.name}")
    else:
        print(f"agent:   {st['agent']}\nstory:   {st['voice']['story']}\nreplies: {st['voice']['replies']}")


if __name__ == "__main__":
    main()

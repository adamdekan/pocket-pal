"""Stories: written, checked, then spoken a paragraph at a time while the next is made."""
from . import guard
from .agent import REVIEW, STORY, AgentError

BUILT_IN = [
    "Once upon a time, a little bunny named Pip lived in a cosy hole under a big green tree.",
    "One night, Pip could not sleep. Hop, hop, hop, went Pip. Pip hopped to the owl. Owl, how do you sleep? I close my eyes, said the owl, and I think of something nice.",
    "Hop, hop, hop, went Pip. Pip hopped to the hedgehog. Hedgehog, how do you sleep? I curl up small and warm, said the hedgehog.",
    "Hop, hop, hop, went Pip, all the way home. Pip curled up small and warm. Pip closed both eyes. Pip thought of something nice: a big orange carrot, and a hug from Mummy bunny.",
    "The moon said, good night, Pip. The stars said, good night, Pip. And Pip was fast asleep. Good night.",
]


async def write(agent, topic: str, words: int, log) -> list[str]:
    """Paragraphs that passed the check; the built-in story when two tries did not."""
    if guard.bad(topic):
        log("story_refused", why="topic")
        return BUILT_IN
    for _ in range(2):
        try:
            raw = await agent.write(STORY.format(words=words), f"The story is about: {guard.plain(topic)[:160]}")
            parts, why = guard.story(raw, words)
            if not why:
                verdict = await agent.write(REVIEW, "\n\n".join(parts))
                if verdict.strip().strip(".*").upper() == "SAFE":
                    return parts
                why = "review"
        except AgentError as e:
            why = str(e)
        log("story_refused", why=why)
    return BUILT_IN

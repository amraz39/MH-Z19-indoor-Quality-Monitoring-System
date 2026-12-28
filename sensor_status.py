"""Interpret optional firmware status tags without treating cached CO2 as fresh."""
def co2_unavailable(message):
    if not isinstance(message, str):
        return False  # Older firmware does not publish freshness tags.
    return any(tag in message for tag in ("[CO2_STALE]", "[COLD_WARMUP]", "[OFFSET_RECOVERY]"))

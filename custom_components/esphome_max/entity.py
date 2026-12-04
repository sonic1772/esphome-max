"""Gemeinsame Basis der Entitäten."""

from __future__ import annotations

from collections.abc import Callable

from homeassistant.core import HomeAssistant, callback
from homeassistant.helpers.dispatcher import async_dispatcher_connect
from homeassistant.helpers.entity import Entity
from homeassistant.helpers.entity_platform import AddEntitiesCallback

from .const import SIGNAL_NEW_DEVICE, SIGNAL_UPDATE
from .hub import MaxDevice, MaxHub, fmt


class MaxEntity(Entity):
    """Entität eines MAX!-Geräts; aktualisiert sich bei jedem Telegramm des Geräts."""

    _attr_has_entity_name = True
    _attr_should_poll = False

    def __init__(self, hub: MaxHub, dev: MaxDevice, key: str) -> None:
        self.hub = hub
        self.dev = dev
        self._attr_unique_id = f"{fmt(dev.address)}_{key}"
        self._attr_device_info = hub.device_info(dev)

    async def async_added_to_hass(self) -> None:
        self.hub.link_via_bridge(self.dev)
        self.async_on_remove(
            async_dispatcher_connect(
                self.hass,
                SIGNAL_UPDATE.format(entry_id=self.hub.entry.entry_id, address=self.dev.address),
                self._handle_update,
            )
        )

    @callback
    def _handle_update(self) -> None:
        self.async_write_ha_state()


def setup_platform(
    hass: HomeAssistant,
    hub: MaxHub,
    async_add_entities: AddEntitiesCallback,
    factory: Callable[[MaxHub, MaxDevice], list[Entity]],
) -> Callable[[], None]:
    """Entitäten für alle bekannten Geräte anlegen und für neu angelernte nachziehen."""
    entities: list[Entity] = []
    for dev in hub.devices.values():
        entities.extend(factory(hub, dev))
    if entities:
        async_add_entities(entities)

    @callback
    def _new(dev: MaxDevice) -> None:
        new = factory(hub, dev)
        if new:
            async_add_entities(new)

    return async_dispatcher_connect(hass, SIGNAL_NEW_DEVICE.format(entry_id=hub.entry.entry_id), _new)

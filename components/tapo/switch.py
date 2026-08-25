import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import switch
from esphome.const import CONF_ID

from . import TapoHub

DEPENDENCIES = ["tapo"]

CONF_TAPO_ID = "tapo_id"
CONF_OUTPUT_ID = "output_id"

tapo_ns = cg.esphome_ns.namespace("tapo")
TapoSwitch = tapo_ns.class_("TapoSwitch", switch.Switch, cg.Component)

CONFIG_SCHEMA = switch.switch_schema(TapoSwitch).extend(
    {
        cv.GenerateID(CONF_OUTPUT_ID): cv.declare_id(TapoSwitch),
        cv.Required(CONF_TAPO_ID): cv.use_id(TapoHub),
    }
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_OUTPUT_ID])
    await cg.register_component(var, config)
    await cg.register_parented(var, config[CONF_TAPO_ID])
    await switch.register_switch(var, config)
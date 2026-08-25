import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import light
from esphome.const import CONF_ID

from . import TapoHub

DEPENDENCIES = ["tapo"]

CONF_TAPO_ID = "tapo_id"
CONF_OUTPUT_ID = "output_id"

tapo_ns = cg.esphome_ns.namespace("tapo")
TapoLight = tapo_ns.class_("TapoLight", light.LightOutput, cg.Component)

CONFIG_SCHEMA = light.LIGHT_SCHEMA.extend(
    {
        cv.GenerateID(CONF_OUTPUT_ID): cv.declare_id(TapoLight),
        cv.Required(CONF_TAPO_ID): cv.use_id(TapoHub),
    }
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_OUTPUT_ID])
    await cg.register_component(var, config)
    await cg.register_parented(var, config[CONF_TAPO_ID])
    await light.register_light(var, config)

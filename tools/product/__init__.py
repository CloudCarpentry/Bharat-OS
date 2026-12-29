"""Product-oriented planning, target selection, building, and manifest verification (BH-HWP-001C / BH-DEL-002)."""

from tools.product.builder import build_product
from tools.product.manifest import generate_product_manifest, verify_product_manifest
from tools.product.planner import build_product_plan
from tools.product.target_selector import select_target_for_product

__all__ = [
    "build_product",
    "build_product_plan",
    "generate_product_manifest",
    "select_target_for_product",
    "verify_product_manifest",
]

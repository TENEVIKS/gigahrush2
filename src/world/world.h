#pragma once
#include "world/cell_field.h"
#include "world/field.h"
#include "world/field_names.h"
#include "world/gravity.h"
#include "world/mask.h"
#include "world/macro_grid.h"
#include "world/subfield.h"
#include "world/support.h"

namespace giga {

class World {
public:
    World() = default;
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&& o)
        : grid_(std::move(o.grid_)),
          fields_(std::move(o.fields_)),
          subfields_(std::move(o.subfields_)),
          gravity_(std::move(o.gravity_)),
          masks_(std::move(o.masks_)),
          support_(std::move(o.support_)) {
        invalidate_slots();
        o.invalidate_slots();
    }
    World& operator=(World&& o) {
        if (this == &o) return *this;
        grid_ = std::move(o.grid_);
        fields_ = std::move(o.fields_);
        subfields_ = std::move(o.subfields_);
        gravity_ = std::move(o.gravity_);
        masks_ = std::move(o.masks_);
        support_ = std::move(o.support_);
        invalidate_slots();
        o.invalidate_slots();
        return *this;
    }

    MacroGrid& grid() { return grid_; }
    const MacroGrid& grid() const { return grid_; }

    SubFieldRegistry& subfields() { return subfields_; }
    const SubFieldRegistry& subfields() const { return subfields_; }

    GravityField& gravity() { return gravity_; }
    const GravityField& gravity() const { return gravity_; }

    FloorMasks& masks() { return masks_; }
    const FloorMasks& masks() const { return masks_; }

    SupportCourt& support() { return support_; }
    const SupportCourt& support() const { return support_; }

    SubField<CellType>* cached_sub_material() {
        if (slots_.subFieldsCount != subfields_.count()) sync_subfields();
        return slots_.subMat;
    }
    const SubField<CellType>* cached_sub_material() const {
        if (slots_.subFieldsCount == subfields_.count()) return slots_.subMat;
        return subfields_.find<CellType>(kSubMaterialName);
    }
    SubField<CellType>& get_or_create_sub_material() {
        if (slots_.subFieldsCount != subfields_.count()) sync_subfields();
        if (slots_.subMat) return *slots_.subMat;
        SubField<CellType>& ref =
            subfields_.get_or_create<CellType>(kSubMaterialName);
        sync_subfields();
        return ref;
    }
    Field<std::uint32_t>* cached_medium_level() {
        if (slots_.fieldsCount != fields_.count()) sync_fields();
        return slots_.medLevel;
    }
    const Field<std::uint32_t>* cached_medium_level() const {
        if (slots_.fieldsCount == fields_.count()) return slots_.medLevel;
        return fields_.find<std::uint32_t>(kMediumLevelField);
    }
    Field<std::uint32_t>& get_or_create_medium_level() {
        if (slots_.fieldsCount != fields_.count()) sync_fields();
        if (slots_.medLevel) return *slots_.medLevel;
        Field<std::uint32_t>& ref =
            fields_.get_or_create<std::uint32_t>(kMediumLevelField);
        sync_fields();
        return ref;
    }
    Field<std::uint8_t>* cached_medium_mobile() {
        if (slots_.fieldsCount != fields_.count()) sync_fields();
        return slots_.medMobile;
    }
    const Field<std::uint8_t>* cached_medium_mobile() const {
        if (slots_.fieldsCount == fields_.count()) return slots_.medMobile;
        return fields_.find<std::uint8_t>(kMediumMobileField);
    }
    Field<std::uint8_t>& get_or_create_medium_mobile() {
        if (slots_.fieldsCount != fields_.count()) sync_fields();
        if (slots_.medMobile) return *slots_.medMobile;
        Field<std::uint8_t>& ref =
            fields_.get_or_create<std::uint8_t>(kMediumMobileField);
        sync_fields();
        return ref;
    }
    Field<std::uint32_t>* cached_medium_harm() {
        if (slots_.fieldsCount != fields_.count()) sync_fields();
        return slots_.medHarm;
    }
    const Field<std::uint32_t>* cached_medium_harm() const {
        if (slots_.fieldsCount == fields_.count()) return slots_.medHarm;
        return fields_.find<std::uint32_t>(kMediumHarmField);
    }
    Field<std::uint32_t>& get_or_create_medium_harm() {
        if (slots_.fieldsCount != fields_.count()) sync_fields();
        if (slots_.medHarm) return *slots_.medHarm;
        Field<std::uint32_t>& ref =
            fields_.get_or_create<std::uint32_t>(kMediumHarmField);
        sync_fields();
        return ref;
    }
    Field<std::uint8_t>* cached_anomaly() {
        if (slots_.fieldsCount != fields_.count()) sync_fields();
        return slots_.anomaly;
    }
    const Field<std::uint8_t>* cached_anomaly() const {
        if (slots_.fieldsCount == fields_.count()) return slots_.anomaly;
        return fields_.find<std::uint8_t>(kAnomalyField);
    }
    Field<std::uint8_t>& get_or_create_anomaly() {
        if (slots_.fieldsCount != fields_.count()) sync_fields();
        if (slots_.anomaly) return *slots_.anomaly;
        Field<std::uint8_t>& ref = fields_.get_or_create<std::uint8_t>(kAnomalyField);
        sync_fields();
        return ref;
    }
    std::uint8_t cell(CellField f, int x, int y, int z) const {
        const std::size_t i = static_cast<std::size_t>(f);
        const Field<std::uint8_t>* field =
            slots_.fieldsCount == fields_.count()
                ? slots_.cell[i]
                : fields_.find<std::uint8_t>(kCellFieldNames[i]);
        return field != nullptr ? field->at(x, y, z) : std::uint8_t{0};
    }
    Field<std::uint8_t>& cell_field_mut(CellField f) {
        const std::size_t i = static_cast<std::size_t>(f);
        if (slots_.fieldsCount != fields_.count()) sync_fields();
        if (slots_.cell[i]) return *slots_.cell[i];
        Field<std::uint8_t>& ref = fields_.get_or_create<std::uint8_t>(kCellFieldNames[i]);
        sync_fields();
        return ref;
    }
    bool has_any_medium_field() {
        if (slots_.fieldsCount != fields_.count()) sync_fields();
        return slots_.medLevel || slots_.medMobile || slots_.medHarm;
    }

private:
    struct FieldSlots {
        std::size_t fieldsCount = 0;
        std::size_t subFieldsCount = 0;
        SubField<CellType>* subMat = nullptr;
        Field<std::uint32_t>* medLevel = nullptr;
        Field<std::uint8_t>* medMobile = nullptr;
        Field<std::uint32_t>* medHarm = nullptr;
        Field<std::uint8_t>* anomaly = nullptr;
        Field<std::uint8_t>* cell[kCellFieldCount] = {};
    };

    void invalidate_slots() {
        slots_.fieldsCount = ~std::size_t{0};
        slots_.subFieldsCount = ~std::size_t{0};
        slots_.subMat = nullptr;
        slots_.medLevel = nullptr;
        slots_.medMobile = nullptr;
        slots_.medHarm = nullptr;
        slots_.anomaly = nullptr;
        for (Field<std::uint8_t>*& c : slots_.cell) c = nullptr;
    }
    void sync_subfields() {
        slots_.subMat = subfields_.find<CellType>(kSubMaterialName);
        slots_.subFieldsCount = subfields_.count();
    }
    void sync_fields() {
        slots_.medLevel = fields_.find<std::uint32_t>(kMediumLevelField);
        slots_.medMobile = fields_.find<std::uint8_t>(kMediumMobileField);
        slots_.medHarm = fields_.find<std::uint32_t>(kMediumHarmField);
        slots_.anomaly = fields_.find<std::uint8_t>(kAnomalyField);
        for (std::size_t i = 0; i < kCellFieldCount; ++i)
            slots_.cell[i] = fields_.find<std::uint8_t>(kCellFieldNames[i]);
        slots_.fieldsCount = fields_.count();
    }

    MacroGrid grid_;
    FieldRegistry fields_;
    SubFieldRegistry subfields_;
    GravityField gravity_;
    FloorMasks masks_;
    SupportCourt support_;
    FieldSlots slots_;
};

}

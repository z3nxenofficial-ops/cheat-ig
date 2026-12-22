/* Cargo IDs from the exported catalogue; CargoViewDescriptions and images checked on build 26726105. */
#ifndef RR_CARGO_CATALOG_H
#define RR_CARGO_CATALOG_H
#define RR_CARGO_COUNT 81
#define RR_CARGO_ATLAS_WIDTH 1600
#define RR_CARGO_ATLAS_HEIGHT 1628
#define RR_CARGO_SETTINGS(X) \
    X(cargo_show_bank_cash_bag, 1, 0, 1) \
    X(cargo_show_bush_growing_1, 1, 0, 1) \
    X(cargo_show_bush_growing_2, 1, 0, 1) \
    X(cargo_show_bush_growing_3, 1, 0, 1) \
    X(cargo_show_bush_mature_1, 1, 0, 1) \
    X(cargo_show_bush_mature_2, 1, 0, 1) \
    X(cargo_show_bush_mature_3, 1, 0, 1) \
    X(cargo_show_cargo_alcohol_grade_1, 1, 0, 1) \
    X(cargo_show_cargo_alcohol_grade_2, 1, 0, 1) \
    X(cargo_show_cargo_alcohol_grade_3, 1, 0, 1) \
    X(cargo_show_cargo_ammo, 1, 0, 1) \
    X(cargo_show_cargo_ammo_common, 1, 0, 1) \
    X(cargo_show_cargo_carparts, 1, 0, 1) \
    X(cargo_show_cargo_carparts_common, 1, 0, 1) \
    X(cargo_show_cargo_electronics, 1, 0, 1) \
    X(cargo_show_cargo_electronics_common, 1, 0, 1) \
    X(cargo_show_cargo_equip, 1, 0, 1) \
    X(cargo_show_cargo_equip_common, 1, 0, 1) \
    X(cargo_show_cargo_jewelry, 1, 0, 1) \
    X(cargo_show_cargo_jewelry_common, 1, 0, 1) \
    X(cargo_show_cargo_medicine, 1, 0, 1) \
    X(cargo_show_cargo_medicine_common, 1, 0, 1) \
    X(cargo_show_cargo_minimarket, 1, 0, 1) \
    X(cargo_show_cargo_minimarket_common, 1, 0, 1) \
    X(cargo_show_cargo_safe, 1, 0, 1) \
    X(cargo_show_cargo_safe_legendary, 1, 0, 1) \
    X(cargo_show_cargo_statue_1, 1, 0, 1) \
    X(cargo_show_cargo_statue_2, 1, 0, 1) \
    X(cargo_show_cargo_statue_3, 1, 0, 1) \
    X(cargo_show_cargo_statue_4, 1, 0, 1) \
    X(cargo_show_cash_bag, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_0, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_1, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_10, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_11, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_12, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_13, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_14, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_15, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_16, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_17, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_18, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_19, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_2, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_20, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_21, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_22, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_23, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_24, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_25, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_26, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_27, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_28, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_29, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_3, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_30, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_31, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_32, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_33, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_4, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_5, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_6, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_7, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_8, 1, 0, 1) \
    X(cargo_show_collection_reward_cargo_9, 1, 0, 1) \
    X(cargo_show_drugs_bag_0, 1, 0, 1) \
    X(cargo_show_drugs_bag_1, 1, 0, 1) \
    X(cargo_show_drugs_bag_2, 1, 0, 1) \
    X(cargo_show_hard_crystal_1, 1, 0, 1) \
    X(cargo_show_hard_crystal_2, 1, 0, 1) \
    X(cargo_show_hard_crystal_3, 1, 0, 1) \
    X(cargo_show_reagents_1, 1, 0, 1) \
    X(cargo_show_reagents_2, 1, 0, 1) \
    X(cargo_show_soft_crystal_1, 1, 0, 1) \
    X(cargo_show_soft_crystal_2, 1, 0, 1) \
    X(cargo_show_soft_crystal_3, 1, 0, 1) \
    X(cargo_show_suitcase, 1, 0, 1) \
    X(cargo_show_suitcase_2, 1, 0, 1) \
    X(cargo_show_suitcase_3, 1, 0, 1) \
    X(cargo_show_valuable_cargo, 1, 0, 1) \
    X(cargo_show_weapon_box_1, 1, 0, 1)
typedef struct {const char* id;const char* title;const char* setting;int rarity,key,x,y,w,h;} RR_CARGO_CATALOG_ITEM;
static const RR_CARGO_CATALOG_ITEM rr_cargo_catalog[RR_CARGO_COUNT] = {
    {"bank_cash_bag","Bank Money Bag","cargo_show_bank_cash_bag",5,1472996394,39,8,121,108},
    {"bush_growing_1","Growing Bush","cargo_show_bush_growing_1",2,1182404673,265,8,69,108},
    {"bush_growing_2","Growing Bush","cargo_show_bush_growing_2",4,1132071816,465,8,69,108},
    {"bush_growing_3","Growing Bush","cargo_show_bush_growing_3",5,1148849435,665,8,69,108},
    {"bush_mature_1","Mature Bush","cargo_show_bush_mature_1",2,760141264,865,8,69,108},
    {"bush_mature_2","Mature Bush","cargo_show_bush_mature_2",4,810474121,1065,8,69,108},
    {"bush_mature_3","Mature Bush","cargo_show_bush_mature_3",5,793696502,1265,8,69,108},
    {"cargo_alcohol_grade_1","Contraband Cargo","cargo_show_cargo_alcohol_grade_1",2,698193046,1423,8,153,108},
    {"cargo_alcohol_grade_2","Premium Cargo","cargo_show_cargo_alcohol_grade_2",4,681415427,21,156,157,108},
    {"cargo_alcohol_grade_3","Rarity Cargo","cargo_show_cargo_alcohol_grade_3",5,664637808,224,156,151,108},
    {"cargo_ammo","Weapon Parts Box","cargo_show_cargo_ammo",4,1109188166,426,156,147,108},
    {"cargo_ammo_common","Weapon Parts Box","cargo_show_cargo_ammo_common",2,1601900746,626,156,147,108},
    {"cargo_carparts","Spare Parts Crate","cargo_show_cargo_carparts",4,2052468356,823,156,154,108},
    {"cargo_carparts_common","Spare Parts Crate","cargo_show_cargo_carparts_common",2,956590232,1023,156,154,108},
    {"cargo_electronics","Electronics Crate","cargo_show_cargo_electronics",4,2027961851,1223,156,154,108},
    {"cargo_electronics_common","Electronics Crate","cargo_show_cargo_electronics_common",2,1750726029,1423,156,154,108},
    {"cargo_equip","Equipment Crate","cargo_show_cargo_equip",4,1594843420,32,304,136,108},
    {"cargo_equip_common","Equipment Crate","cargo_show_cargo_equip_common",2,588612256,232,304,136,108},
    {"cargo_jewelry","Jewelry Box","cargo_show_cargo_jewelry",4,1151464174,423,304,154,108},
    {"cargo_jewelry_common","Jewelry Box","cargo_show_cargo_jewelry_common",2,439530434,623,304,154,108},
    {"cargo_medicine","Medications Crate","cargo_show_cargo_medicine",4,279667064,823,304,154,108},
    {"cargo_medicine_common","Medications Crate","cargo_show_cargo_medicine_common",2,639450388,1023,304,154,108},
    {"cargo_minimarket","Alcohol Crate","cargo_show_cargo_minimarket",4,247936387,1223,304,154,108},
    {"cargo_minimarket_common","Alcohol Crate","cargo_show_cargo_minimarket_common",2,1072582117,1423,304,154,108},
    {"cargo_safe","Portable Safe","cargo_show_cargo_safe",5,1617905909,26,452,147,108},
    {"cargo_safe_legendary","Expensive Safe","cargo_show_cargo_safe_legendary",6,447352299,225,452,149,108},
    {"cargo_statue_1","Golden Statue","cargo_show_cargo_statue_1",5,232755852,450,452,100,108},
    {"cargo_statue_2","Golden Statue","cargo_show_cargo_statue_2",5,283088709,654,452,92,108},
    {"cargo_statue_3","Golden Statue","cargo_show_cargo_statue_3",5,266311090,853,452,93,108},
    {"cargo_statue_4","Golden Statue","cargo_show_cargo_statue_4",5,182422995,1046,452,107,108},
    {"cash_bag","Closed Money Bag","cargo_show_cash_bag",2,826404279,1240,452,119,108},
    {"collection_reward_cargo_0","Collection Crate 0","cargo_show_collection_reward_cargo_0",2,2071531257,1418,452,163,108},
    {"collection_reward_cargo_1","Collection Crate 1","cargo_show_collection_reward_cargo_1",2,2054753638,18,600,163,108},
    {"collection_reward_cargo_10","Collection Crate 10","cargo_show_collection_reward_cargo_10",2,579862114,219,600,161,108},
    {"collection_reward_cargo_11","Collection Crate 11","cargo_show_collection_reward_cargo_11",2,596639733,419,600,161,108},
    {"collection_reward_cargo_12","Collection Crate 12","cargo_show_collection_reward_cargo_12",2,546306876,619,600,161,108},
    {"collection_reward_cargo_13","Collection Crate 13","cargo_show_collection_reward_cargo_13",2,563084495,819,600,161,108},
    {"collection_reward_cargo_14","Rare Collection Crate 14","cargo_show_collection_reward_cargo_14",4,512751638,1015,600,170,108},
    {"collection_reward_cargo_15","Rare Collection Crate 15","cargo_show_collection_reward_cargo_15",4,529529257,1215,600,170,108},
    {"collection_reward_cargo_16","Rare Collection Crate 16","cargo_show_collection_reward_cargo_16",4,479196400,1415,600,170,108},
    {"collection_reward_cargo_17","Rare Collection Crate 17","cargo_show_collection_reward_cargo_17",4,495974019,15,748,170,108},
    {"collection_reward_cargo_18","Rare Collection Crate 18","cargo_show_collection_reward_cargo_18",4,714083066,215,748,170,108},
    {"collection_reward_cargo_19","Rare Collection Crate 19","cargo_show_collection_reward_cargo_19",4,730860685,415,748,170,108},
    {"collection_reward_cargo_2","Collection Crate 2","cargo_show_collection_reward_cargo_2",2,2037976019,618,748,163,108},
    {"collection_reward_cargo_20","Rare Collection Crate 20","cargo_show_collection_reward_cargo_20",4,479049305,815,748,170,108},
    {"collection_reward_cargo_21","Rare Collection Crate 21","cargo_show_collection_reward_cargo_21",4,462271686,1015,748,170,108},
    {"collection_reward_cargo_22","Rare Collection Crate 22","cargo_show_collection_reward_cargo_22",4,445494067,1215,748,170,108},
    {"collection_reward_cargo_23","Rare Collection Crate 23","cargo_show_collection_reward_cargo_23",4,428716448,1415,748,170,108},
    {"collection_reward_cargo_24","Unique Collection Crate 24","cargo_show_collection_reward_cargo_24",5,546159781,18,896,164,108},
    {"collection_reward_cargo_25","Unique Collection Crate 25","cargo_show_collection_reward_cargo_25",5,529382162,218,896,164,108},
    {"collection_reward_cargo_26","Unique Collection Crate 26","cargo_show_collection_reward_cargo_26",5,512604543,418,896,164,108},
    {"collection_reward_cargo_27","Unique Collection Crate 27","cargo_show_collection_reward_cargo_27",5,495826924,618,896,164,108},
    {"collection_reward_cargo_28","Unique Collection Crate 28","cargo_show_collection_reward_cargo_28",5,613270257,818,896,164,108},
    {"collection_reward_cargo_29","Unique Collection Crate 29","cargo_show_collection_reward_cargo_29",5,596492638,1018,896,164,108},
    {"collection_reward_cargo_3","Collection Crate 3","cargo_show_collection_reward_cargo_3",2,2021198400,1218,896,163,108},
    {"collection_reward_cargo_30","Unique Collection Crate 30","cargo_show_collection_reward_cargo_30",5,378236496,1418,896,164,108},
    {"collection_reward_cargo_31","Unique Collection Crate 31","cargo_show_collection_reward_cargo_31",5,395014115,18,1044,164,108},
    {"collection_reward_cargo_32","Unique Collection Crate 32","cargo_show_collection_reward_cargo_32",5,411791734,218,1044,164,108},
    {"collection_reward_cargo_33","Unique Collection Crate 33","cargo_show_collection_reward_cargo_33",5,428569353,418,1044,164,108},
    {"collection_reward_cargo_4","Collection Crate 4","cargo_show_collection_reward_cargo_4",2,2138641733,618,1044,163,108},
    {"collection_reward_cargo_5","Collection Crate 5","cargo_show_collection_reward_cargo_5",2,2121864114,818,1044,163,108},
    {"collection_reward_cargo_6","Collection Crate 6","cargo_show_collection_reward_cargo_6",2,2105086495,1018,1044,163,108},
    {"collection_reward_cargo_7","Collection Crate 7","cargo_show_collection_reward_cargo_7",2,2088308876,1219,1044,161,108},
    {"collection_reward_cargo_8","Collection Crate 8","cargo_show_collection_reward_cargo_8",2,58268561,1419,1044,161,108},
    {"collection_reward_cargo_9","Collection Crate 9","cargo_show_collection_reward_cargo_9",2,41490942,19,1192,161,108},
    {"drugs_bag_0","Powder Bag","cargo_show_drugs_bag_0",2,1046872338,229,1192,142,108},
    {"drugs_bag_1","Pure Powder Bag","cargo_show_drugs_bag_1",4,1063649957,429,1192,141,108},
    {"drugs_bag_2","Perfect Powder Bag","cargo_show_drugs_bag_2",5,1013317100,629,1192,142,108},
    {"hard_crystal_1","Hard Crystals","cargo_show_hard_crystal_1",2,66280301,818,1192,163,108},
    {"hard_crystal_2","Hard Crystals","cargo_show_hard_crystal_2",4,15947444,1018,1192,163,108},
    {"hard_crystal_3","Hard Crystals","cargo_show_hard_crystal_3",5,32725063,1218,1192,163,108},
    {"reagents_1","Reagent Canisters","cargo_show_reagents_1",2,1710946270,1453,1192,93,108},
    {"reagents_2","Quality Reagents","cargo_show_reagents_2",4,1694168651,53,1340,93,108},
    {"soft_crystal_1","Crystalline Concentrate","cargo_show_soft_crystal_1",2,921674820,218,1340,163,108},
    {"soft_crystal_2","Crystalline Concentrate","cargo_show_soft_crystal_2",4,972007677,418,1340,163,108},
    {"soft_crystal_3","Crystalline Concentrate","cargo_show_soft_crystal_3",5,955230058,618,1340,163,108},
    {"suitcase","White Suitcase","cargo_show_suitcase",2,1088167340,862,1340,76,108},
    {"suitcase_2","Blue Suitcase","cargo_show_suitcase_2",2,7628129,1062,1340,76,108},
    {"suitcase_3","Red Suitcase","cargo_show_suitcase_3",2,2138334158,1262,1340,76,108},
    {"valuable_cargo","Valuable Cargo","cargo_show_valuable_cargo",5,628202468,1426,1340,147,108},
    {"weapon_box_1","Weapon Parts Box","cargo_show_weapon_box_1",5,1874175707,26,1488,147,108},
};
#endif

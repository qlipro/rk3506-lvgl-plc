#ifndef DUEL_DATA_H
#define DUEL_DATA_H

/* 自动生成：卡表 + 卡组定义。名称/效果取 en-US（板上无中文字库）。 */
#include <stdint.h>

typedef struct {
    uint32_t code, alias, type, atk, def, level, race, attr;
    const char *name;
    const char *desc;
} duel_card_row;

typedef struct { uint32_t code, count; } duel_deck_entry;

static const duel_card_row k_duel_cards[] = {
    { 4031928U, 0U, 2U, 0, 0, 0U, 0U, 0U,
      "Change of Heart",
      "Target 1 monster your opponent controls; take control of it until the End Phase." },
    { 5053103U, 0U, 17U, 1700, 1000, 4U, 32768U, 1U,
      "Battle Ox",
      "A monster with tremendous power, it destroys enemies with a swing of its axe." },
    { 7572887U, 0U, 33U, 1500, 1600, 4U, 1U, 16U,
      "D.D. Warrior Lady",
      "After damage calculation, when this card battles an opponent's monster: You can banish that monster, also banish this card." },
    { 12580477U, 0U, 2U, 0, 0, 0U, 0U, 0U,
      "Raigeki",
      "Destroy all monsters your opponent controls." },
    { 13039848U, 0U, 17U, 1300, 2000, 3U, 256U, 1U,
      "Giant Soldier of Stone",
      "A giant warrior made of stone. A punch from this creature has earth-shaking results." },
    { 14087893U, 0U, 65538U, 0, 0, 0U, 0U, 0U,
      "Book of Moon",
      "Target 1 face-up monster on the field; change that target to face-down Defense Position." },
    { 19613556U, 0U, 2U, 0, 0, 0U, 0U, 0U,
      "Heavy Storm",
      "Destroy all Spell and Trap Cards on the field." },
    { 23995346U, 0U, 65U, 4500, 3800, 12U, 8192U, 16U,
      "Blue-Eyes Ultimate Dragon",
      "\"Blue-Eyes White Dragon\" + \"Blue-Eyes White Dragon\" + \"Blue-Eyes White Dragon\"" },
    { 24094653U, 0U, 2U, 0, 0, 0U, 0U, 0U,
      "Polymerization",
      "Fusion Summon 1 Fusion Monster from your Extra Deck, using monsters from your hand or field." },
    { 31305911U, 0U, 33U, 300, 500, 3U, 4U, 16U,
      "Marshmallon",
      "Cannot be destroyed by battle. After damage calculation, if this card was attacked, and was face-down at the start of the Damage Step: The attacking player takes 1000 damage." },
    { 40640057U, 0U, 33U, 300, 200, 1U, 8U, 32U,
      "Kuriboh",
      "During damage calculation, if your opponent's monster attacks (Quick Effect): You can discard this card; you take no battle damage from that battle." },
    { 42035044U, 0U, 33U, 2000, 1600, 4U, 32768U, 1U,
      "Panther Warrior",
      "This card cannot declare an attack unless you Tribute 1 monster." },
    { 44095762U, 0U, 4U, 0, 0, 0U, 0U, 0U,
      "Mirror Force",
      "When an opponent's monster declares an attack: Destroy all your opponent's Attack Position monsters." },
    { 46986414U, 0U, 17U, 2500, 2100, 7U, 2U, 32U,
      "Dark Magician",
      "The ultimate wizard in terms of attack and defense." },
    { 53129443U, 0U, 2U, 0, 0, 0U, 0U, 0U,
      "Dark Hole",
      "Destroy all monsters on the field." },
    { 55144522U, 0U, 2U, 0, 0, 0U, 0U, 0U,
      "Pot of Greed",
      "Draw 2 cards." },
    { 70781052U, 0U, 17U, 2500, 1200, 6U, 8U, 32U,
      "Summoned Skull",
      "A fiend with dark powers for confusing the enemy. Among the Fiend-Type monsters, this monster boasts considerable force.	\n(This card is always treated as an \"Archfiend\" card.)" },
    { 72302403U, 0U, 2U, 0, 0, 0U, 0U, 0U,
      "Swords of Revealing Light",
      "After this card's activation, it remains on the field, but you must destroy it during the End Phase of your opponent's 3rd turn. When this card is activated: If your opponent controls a face-down monster, flip all monsters they control face-up. While this card is face-up on the field, your opponent's monsters cannot declare an attack." },
    { 74677422U, 0U, 17U, 2400, 2000, 7U, 8192U, 32U,
      "Red-Eyes Black Dragon",
      "A ferocious dragon with a deadly attack." },
    { 83764718U, 0U, 2U, 0, 0, 0U, 0U, 0U,
      "Monster Reborn",
      "Target 1 monster in either GY; Special Summon it." },
    { 89631139U, 0U, 17U, 3000, 2500, 8U, 8192U, 16U,
      "Blue-Eyes White Dragon",
      "This legendary dragon is a powerful engine of destruction. Virtually invincible, very few have faced this awesome creature and lived to tell the tale." },
    { 91152256U, 0U, 17U, 1400, 1200, 4U, 1U, 1U,
      "Celtic Guardian",
      "An elf who learned to wield a sword, he baffles enemies with lightning-swift attacks." },
    { 97590747U, 0U, 17U, 1800, 1000, 4U, 8U, 32U,
      "La Jinn the Mystical Genie of the Lamp",
      "A genie of the lamp that is at the beck and call of its master." },
};
#define DUEL_CARD_COUNT ((int)(sizeof(k_duel_cards)/sizeof(k_duel_cards[0])))

/* P0 人类主卡组 */
static const duel_deck_entry k_duel_deck_human[] = { {4031928U,1U}, {5053103U,3U}, {12580477U,2U}, {13039848U,3U}, {14087893U,1U}, {19613556U,2U}, {24094653U,2U}, {40640057U,2U}, {42035044U,1U}, {44095762U,3U}, {53129443U,2U}, {55144522U,3U}, {70781052U,1U}, {72302403U,3U}, {83764718U,2U}, {89631139U,3U}, {91152256U,3U}, {97590747U,3U} };
#define k_duel_deck_human_N ((int)(sizeof(k_duel_deck_human)/sizeof(k_duel_deck_human[0])))
/* P1 人机主卡组 */
static const duel_deck_entry k_duel_deck_ai[] = { {4031928U,1U}, {5053103U,2U}, {7572887U,2U}, {12580477U,2U}, {14087893U,1U}, {19613556U,2U}, {24094653U,2U}, {31305911U,2U}, {42035044U,2U}, {44095762U,2U}, {46986414U,3U}, {53129443U,2U}, {55144522U,2U}, {70781052U,2U}, {72302403U,2U}, {74677422U,3U}, {83764718U,2U}, {91152256U,3U}, {97590747U,3U} };
#define k_duel_deck_ai_N ((int)(sizeof(k_duel_deck_ai)/sizeof(k_duel_deck_ai[0])))

/* 额外卡组（融合怪） */
static const duel_deck_entry k_duel_extra_human[] = { {23995346U,1U} };
#define k_duel_extra_human_N ((int)(sizeof(k_duel_extra_human)/sizeof(k_duel_extra_human[0])))
static const duel_deck_entry k_duel_extra_ai[] = { {23995346U,1U} };
#define k_duel_extra_ai_N ((int)(sizeof(k_duel_extra_ai)/sizeof(k_duel_extra_ai[0])))

#endif /* DUEL_DATA_H */

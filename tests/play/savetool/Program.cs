// Reads HeartGold, SoulSilver and Platinum saves for the play tests, and prepares Platinum ones.
//
//   savetool inspect SAVE               what the save holds, as JSON
//   savetool prepare IN OUT EDIT...     apply edits, then write OUT
//
// Edits, applied in order:
//   strip-illegal             drop party members that PKHeX says could not exist
//   tire                      1 HP each and no PP left in the first move, as after a long cave
//   lead SLOT                 swap a party member, 0 to 5, into the first place
//   withdraw NAME             move the lowest-level boxed NAME to the party, as a PC does
//   drop-item ID              throw an item away
//   fast-text                 set the options menu to fast text and no battle animations
//   clear-badge BIT           take back one badge (Platinum)
//   flag ID 0|1               set or clear an event flag (Platinum)
//   place MAP X Z DIRECTION   stand on a tile; 0 up, 1 down, 2 left, 3 right (Platinum)
//
// HeartGold and SoulSilver story edits belong to hgss-save, which knows what each one implies.
// Prepare refuses to write a save with an illegal party, or one it has emptied: the point is to
// start from something a player could have. A new game has no party yet, and that is fine.

using System.Buffers.Binary;
using System.Text.Json;
using PKHeX.Core;

const int UsageError = 2;
const int UnsupportedSave = 3;
const int IllegalResult = 6;

if (args.Length < 2 || (args[0] == "prepare" && args.Length < 3)) {
  Console.Error.WriteLine("usage: savetool inspect SAVE | savetool prepare IN OUT EDIT...");
  return UsageError;
}

if (!SaveUtil.TryGetSaveFile(File.ReadAllBytes(args[1]), out SaveFile? opened)
    || opened is not (SAV4HGSS or SAV4Pt)) {
  Console.Error.WriteLine($"not a raw HeartGold, SoulSilver or Platinum save: {args[1]}");
  return UnsupportedSave;
}
var save = (SAV4)opened;
if (!save.ChecksumsValid) {
  Console.Error.WriteLine($"checksums do not match: {save.ChecksumInfo}");
  return UnsupportedSave;
}
ParseSettings.InitFromSaveFileData(save);

bool startedEmpty = save.PartyCount == 0;
switch (args[0]) {
  case "inspect":
    Console.WriteLine(JsonSerializer.Serialize(SaveReport.Of(save)));
    return 0;
  case "prepare":
    try {
      SaveEdits.Apply(save, args[3..]);
    } catch (Exception error) when (error is ArgumentException or FormatException) {
      Console.Error.WriteLine(error.Message);
      return UsageError;
    }
    List<string> illegal = SaveReport.IllegalParty(save);
    if ((save.PartyCount == 0 && !startedEmpty) || illegal.Count > 0) {
      Console.Error.WriteLine($"refusing to write: party of {save.PartyCount}, "
                              + $"illegal: {string.Join("; ", illegal)}");
      return IllegalResult;
    }
    File.WriteAllBytes(args[2], save.Write().ToArray());
    return 0;
  default:
    Console.Error.WriteLine($"unknown command: {args[0]}");
    return UsageError;
}

/// <summary>Describes a save in the terms the test cases check.</summary>
internal static class SaveReport {
  /// <summary>Returns the save's contents, ready to be written as JSON.</summary>
  public static object Of(SAV4 save) {
    var hgss = save as SAV4HGSS;
    int badges = hgss?.Badges ?? ((SAV4Sinnoh)save).Badges;
    return new {
      game = save.Version.ToString(),
      trainer = save.OT,
      seconds = (save.PlayedHours * 3600) + (save.PlayedMinutes * 60) + save.PlayedSeconds,
      map = save.M,
      x = save.X,
      y = save.Y,
      money = save.Money,
      badges = int.PopCount(badges) + int.PopCount(hgss?.Badges16 ?? 0),
      badge_bits = badges | ((hgss?.Badges16 ?? 0) << 8),
      seen = save.SeenCount,
      caught = save.CaughtCount,
      boxed = save.BoxData.Count(p => p.Species != 0),
      box_names = save.BoxData.Where(p => p.Species != 0)
          .Select(p => $"{(Species)p.Species} {p.CurrentLevel} {p.OriginalTrainerName}").ToList(),
      items = Items(save),
      party = save.PartyData.Select(Member).ToList(),
    };
  }

  /// <summary>Returns one line for each party member that PKHeX rejects.</summary>
  public static List<string> IllegalParty(SAV4 save) =>
      save.PartyData.Where(p => !new LegalityAnalysis(p).Valid).Select(Why).ToList();

  private static Dictionary<int, int> Items(SAV4 save) {
    var items = new Dictionary<int, int>();
    foreach (InventoryPouch pouch in save.Inventory.Pouches) {
      foreach (InventoryItem item in pouch.Items) {
        if (item.Index != 0 && item.Count > 0) {
          items[item.Index] = items.GetValueOrDefault(item.Index) + item.Count;
        }
      }
    }
    return items;
  }

  private static object Member(PKM p) => new {
    species = p.Species,
    name = ((Species)p.Species).ToString(),
    level = p.CurrentLevel,
    exp = p.EXP,
    hp = p.Stat_HPCurrent,
    max_hp = p.Stat_HPMax,
    status = p.Status_Condition,
    moves = new[] { p.Move1, p.Move2, p.Move3, p.Move4 },
    move_names = new[] { p.Move1, p.Move2, p.Move3, p.Move4 }
        .Select(m => ((Move)m).ToString()).ToList(),
    pp = new[] { p.Move1_PP, p.Move2_PP, p.Move3_PP, p.Move4_PP },
    egg = p.IsEgg,
    legal = new LegalityAnalysis(p).Valid,
  };

  private static string Why(PKM p) {
    var analysis = new LegalityAnalysis(p);
    IEnumerable<string> reasons = analysis.Results
        .Where(r => !r.Valid)
        .Select(r => $"{r.Identifier} {r.Result}");
    return $"{(Species)p.Species}: {string.Join(", ", reasons)}";
  }
}

/// <summary>The edits `prepare` knows.</summary>
internal static class SaveEdits {
  // FieldOverworldState starts at 0x1280 with five 20-byte Locations. Continue goes to the
  // fourth one while this flag is set (FieldTask_LoadSavedGameMap), and clears it.
  private const int _specialLocation = 0x1280 + (3 * 20);
  private const int _continueAtSpecialLocation = 2406;
  private const int _noWarp = -1;

  /// <summary>Applies `edits`, a flat list of names and arguments, to `save`.</summary>
  public static void Apply(SAV4 save, string[] edits) {
    var rest = new Queue<string>(edits);
    while (rest.TryDequeue(out string? edit)) {
      switch (edit) {
        case "strip-illegal":
          save.PartyData = save.PartyData.Where(p => new LegalityAnalysis(p).Valid).ToList();
          break;
        case "tire":
          save.PartyData = save.PartyData.Select(p => p.IsEgg ? p : Tire(p)).ToList();
          break;
        case "lead":
          SwapToFront(save, Number(rest, edit));
          break;
        case "withdraw":
          Withdraw(save, Word(rest, edit));
          break;
        case "drop-item":
          DropItem(save, Number(rest, edit));
          break;
        case "fast-text":
          SetFastText(save);
          break;
        case "clear-badge":
          SAV4Pt platinum = Platinum(save, edit);
          platinum.Badges = (byte)(platinum.Badges & ~(1 << Number(rest, edit)));
          break;
        case "flag":
          int flag = Number(rest, edit);
          Platinum(save, edit).SetEventFlag(flag, Number(rest, edit) != 0);
          break;
        case "place":
          Place(Platinum(save, edit), Number(rest, edit), Number(rest, edit),
                Number(rest, edit), Number(rest, edit));
          break;
        default:
          throw new ArgumentException($"unknown edit: {edit}");
      }
    }
  }

  private static SAV4Pt Platinum(SAV4 save, string edit) =>
      save as SAV4Pt ?? throw new ArgumentException($"{edit} is for Platinum; use hgss-save");

  private static string Word(Queue<string> rest, string edit) =>
      rest.TryDequeue(out string? text)
          ? text
          : throw new ArgumentException($"{edit} is missing an argument");

  private static int Number(Queue<string> rest, string edit) => int.Parse(Word(rest, edit));

  private static void Withdraw(SAV4 save, string name) {
    IList<PKM> boxed = save.BoxData;
    int index = Enumerable.Range(0, boxed.Count)
        .Where(i => ((Species)boxed[i].Species).ToString() == name)
        .OrderBy(i => boxed[i].CurrentLevel)
        .FirstOrDefault(-1);
    if (index < 0 || save.PartyCount >= 6) {
      throw new ArgumentException($"no {name} in a box, or no room in the party");
    }
    PKM member = boxed[index];
    save.SetBoxSlotAtIndex(save.BlankPKM, index);
    member.ResetPartyStats();
    save.PartyData = [.. save.PartyData, member];
  }

  // The Options word sits just before the trainer's name: text speed in bits 0-3, battle
  // scene (1 is off) in bit 7. The rest is left as the player had it.
  private static void SetFastText(SAV4 save) {
    Span<byte> word = save.General[(save is SAV4HGSS ? 0x60 : 0x64)..];
    int options = BinaryPrimitives.ReadUInt16LittleEndian(word);
    options = (options & ~0x8F) | 0x82;
    BinaryPrimitives.WriteUInt16LittleEndian(word, (ushort)options);
  }

  private static void SwapToFront(SAV4 save, int slot) {
    IList<PKM> party = save.PartyData;
    if (slot < 0 || slot >= party.Count) {
      throw new ArgumentException($"no party member in slot {slot}");
    }
    (party[0], party[slot]) = (party[slot], party[0]);
    save.PartyData = party;
  }

  private static void DropItem(SAV4 save, int id) {
    PlayerBag bag = save.Inventory;
    foreach (InventoryPouch pouch in bag.Pouches) {
      foreach (InventoryItem item in pouch.Items) {
        if (item.Index == id) {
          item.Clear();
        }
      }
      pouch.SortByIndex();
    }
    bag.CopyTo(save);
  }

  private static PKM Tire(PKM p) {
    p.Stat_HPCurrent = 1;
    p.Move1_PP = 0;
    return p;
  }

  private static void Place(SAV4Pt save, int map, int x, int z, int direction) {
    Span<byte> location = save.General[_specialLocation..];
    int[] fields = [map, _noWarp, x, z, direction];
    for (int i = 0; i < fields.Length; i++) {
      BinaryPrimitives.WriteInt32LittleEndian(location[(i * sizeof(int))..], fields[i]);
    }
    save.SetEventFlag(_continueAtSpecialLocation, true);
  }
}

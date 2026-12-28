/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Defiant Storage.
 *
 * Ghoti.io Defiant Storage is free software: you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public License version
 * 3 as published by the Free Software Foundation.
 *
 * Ghoti.io Defiant Storage is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser
 * General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file namespace.h
 * @brief Maps every public name into this build's version namespace.
 *
 * `make check-symbols` fails if an exported symbol is missing from this list.
 */

#ifndef GHOTI_IO_GDEFSTOR_NAMESPACE_H
#define GHOTI_IO_GDEFSTOR_NAMESPACE_H

#include <ghoti.io/defiant-storage/libver.h>

/// @cond HIDDEN_SYMBOLS

#define GDEFSTOR_Allocator GHOTIIO_DEFSTOR(GDEFSTOR_Allocator)
#define GDEFSTOR_Limits GHOTIIO_DEFSTOR(GDEFSTOR_Limits)
#define GDEFSTOR_Query GHOTIIO_DEFSTOR(GDEFSTOR_Query)
#define GDEFSTOR_QueryKind GHOTIIO_DEFSTOR(GDEFSTOR_QueryKind)
#define GDEFSTOR_QueryNode GHOTIIO_DEFSTOR(GDEFSTOR_QueryNode)
#define GDEFSTOR_QueryOp GHOTIIO_DEFSTOR(GDEFSTOR_QueryOp)
#define GDEFSTOR_QueryOperand GHOTIIO_DEFSTOR(GDEFSTOR_QueryOperand)
#define GDEFSTOR_QueryResult GHOTIIO_DEFSTOR(GDEFSTOR_QueryResult)
#define GDEFSTOR_QuerySort GHOTIIO_DEFSTOR(GDEFSTOR_QuerySort)
#define GDEFSTOR_QueryText GHOTIIO_DEFSTOR(GDEFSTOR_QueryText)
#define GDEFSTOR_Result GHOTIIO_DEFSTOR(GDEFSTOR_Result)
#define GDEFSTOR_Store GHOTIIO_DEFSTOR(GDEFSTOR_Store)
#define GDEFSTOR_Write GHOTIIO_DEFSTOR(GDEFSTOR_Write)
#define GDEFSTOR_Diff GHOTIIO_DEFSTOR(GDEFSTOR_Diff)
#define GDEFSTOR_DiffItem GHOTIIO_DEFSTOR(GDEFSTOR_DiffItem)
#define GDEFSTOR_DiffKind GHOTIIO_DEFSTOR(GDEFSTOR_DiffKind)
#define GDEFSTOR_Draft GHOTIIO_DEFSTOR(GDEFSTOR_Draft)
#define GDEFSTOR_DraftInfo GHOTIIO_DEFSTOR(GDEFSTOR_DraftInfo)
#define GDEFSTOR_DraftList GHOTIIO_DEFSTOR(GDEFSTOR_DraftList)
#define GDEFSTOR_Entity GHOTIIO_DEFSTOR(GDEFSTOR_Entity)
#define GDEFSTOR_EntityInfo GHOTIIO_DEFSTOR(GDEFSTOR_EntityInfo)
#define GDEFSTOR_FieldInfo GHOTIIO_DEFSTOR(GDEFSTOR_FieldInfo)
#define GDEFSTOR_FieldSpec GHOTIIO_DEFSTOR(GDEFSTOR_FieldSpec)
#define GDEFSTOR_FieldType GHOTIIO_DEFSTOR(GDEFSTOR_FieldType)
#define GDEFSTOR_History GHOTIIO_DEFSTOR(GDEFSTOR_History)
#define GDEFSTOR_IndexState GHOTIIO_DEFSTOR(GDEFSTOR_IndexState)
#define GDEFSTOR_BlindHit GHOTIIO_DEFSTOR(GDEFSTOR_BlindHit)
#define GDEFSTOR_BlindHits GHOTIIO_DEFSTOR(GDEFSTOR_BlindHits)
#define GDEFSTOR_BlindMac GHOTIIO_DEFSTOR(GDEFSTOR_BlindMac)
#define GDEFSTOR_DraftTree GHOTIIO_DEFSTOR(GDEFSTOR_DraftTree)
#define GDEFSTOR_KeyCipher GHOTIIO_DEFSTOR(GDEFSTOR_KeyCipher)
#define GDEFSTOR_KeyStore GHOTIIO_DEFSTOR(GDEFSTOR_KeyStore)
#define GDEFSTOR_KeyStoreBackend GHOTIIO_DEFSTOR(GDEFSTOR_KeyStoreBackend)
#define GDEFSTOR_Ledger GHOTIIO_DEFSTOR(GDEFSTOR_Ledger)
#define GDEFSTOR_KeyRow GHOTIIO_DEFSTOR(GDEFSTOR_KeyRow)
#define GDEFSTOR_KeyRowKind GHOTIIO_DEFSTOR(GDEFSTOR_KeyRowKind)
#define GDEFSTOR_KeySet GHOTIIO_DEFSTOR(GDEFSTOR_KeySet)
#define GDEFSTOR_LanguageTree GHOTIIO_DEFSTOR(GDEFSTOR_LanguageTree)
#define GDEFSTOR_Languages GHOTIIO_DEFSTOR(GDEFSTOR_Languages)
#define GDEFSTOR_ModelApply GHOTIIO_DEFSTOR(GDEFSTOR_ModelApply)
#define GDEFSTOR_ModelBlind GHOTIIO_DEFSTOR(GDEFSTOR_ModelBlind)
#define GDEFSTOR_ModelBlindFn GHOTIIO_DEFSTOR(GDEFSTOR_ModelBlindFn)
#define GDEFSTOR_ModelBlindHit GHOTIIO_DEFSTOR(GDEFSTOR_ModelBlindHit)
#define GDEFSTOR_ModelBackend GHOTIIO_DEFSTOR(GDEFSTOR_ModelBackend)
#define GDEFSTOR_ModelRecord GHOTIIO_DEFSTOR(GDEFSTOR_ModelRecord)
#define GDEFSTOR_ModelOutbox GHOTIIO_DEFSTOR(GDEFSTOR_ModelOutbox)
#define GDEFSTOR_RecordList GHOTIIO_DEFSTOR(GDEFSTOR_RecordList)
#define GDEFSTOR_SnapshotAbout GHOTIIO_DEFSTOR(GDEFSTOR_SnapshotAbout)
#define GDEFSTOR_SnapshotModule GHOTIIO_DEFSTOR(GDEFSTOR_SnapshotModule)
#define GDEFSTOR_OutboxClaim GHOTIIO_DEFSTOR(GDEFSTOR_OutboxClaim)
#define GDEFSTOR_OutboxEntry GHOTIIO_DEFSTOR(GDEFSTOR_OutboxEntry)
#define GDEFSTOR_ModelClose GHOTIIO_DEFSTOR(GDEFSTOR_ModelClose)
#define GDEFSTOR_ModelDraft GHOTIIO_DEFSTOR(GDEFSTOR_ModelDraft)
#define GDEFSTOR_ModelEntity GHOTIIO_DEFSTOR(GDEFSTOR_ModelEntity)
#define GDEFSTOR_ModelHits GHOTIIO_DEFSTOR(GDEFSTOR_ModelHits)
#define GDEFSTOR_ModelItem GHOTIIO_DEFSTOR(GDEFSTOR_ModelItem)
#define GDEFSTOR_ModelPlan GHOTIIO_DEFSTOR(GDEFSTOR_ModelPlan)
#define GDEFSTOR_ModelRevision GHOTIIO_DEFSTOR(GDEFSTOR_ModelRevision)
#define GDEFSTOR_ModelScanFn GHOTIIO_DEFSTOR(GDEFSTOR_ModelScanFn)
#define GDEFSTOR_ModelState GHOTIIO_DEFSTOR(GDEFSTOR_ModelState)
#define GDEFSTOR_ModelSubjectFn GHOTIIO_DEFSTOR(GDEFSTOR_ModelSubjectFn)
#define GDEFSTOR_ModelSubjectHit GHOTIIO_DEFSTOR(GDEFSTOR_ModelSubjectHit)
#define GDEFSTOR_ModelVisitor GHOTIIO_DEFSTOR(GDEFSTOR_ModelVisitor)
#define GDEFSTOR_QueryMeta GHOTIIO_DEFSTOR(GDEFSTOR_QueryMeta)
#define GDEFSTOR_RevisionInfo GHOTIIO_DEFSTOR(GDEFSTOR_RevisionInfo)
#define GDEFSTOR_RevisionMeta GHOTIIO_DEFSTOR(GDEFSTOR_RevisionMeta)
#define GDEFSTOR_StateInfo GHOTIIO_DEFSTOR(GDEFSTOR_StateInfo)
#define GDEFSTOR_Tree GHOTIIO_DEFSTOR(GDEFSTOR_Tree)
#define GDEFSTOR_TreeItem GHOTIIO_DEFSTOR(GDEFSTOR_TreeItem)
#define GDEFSTOR_SubjectHit GHOTIIO_DEFSTOR(GDEFSTOR_SubjectHit)
#define GDEFSTOR_SubjectHits GHOTIIO_DEFSTOR(GDEFSTOR_SubjectHits)
#define GDEFSTOR_Type GHOTIIO_DEFSTOR(GDEFSTOR_Type)
#define GDEFSTOR_TypeSpec GHOTIIO_DEFSTOR(GDEFSTOR_TypeSpec)
#define GDEFSTOR_Value GHOTIIO_DEFSTOR(GDEFSTOR_Value)

#define gdefstor_allocator_default GHOTIIO_DEFSTOR(gdefstor_allocator_default)
#define gdefstor_bytes_free GHOTIIO_DEFSTOR(gdefstor_bytes_free)
#define gdefstor_limits_default GHOTIIO_DEFSTOR(gdefstor_limits_default)
#define gdefstor_query_result_entity \
  GHOTIIO_DEFSTOR(gdefstor_query_result_entity)
#define gdefstor_query_result_free GHOTIIO_DEFSTOR(gdefstor_query_result_free)
#define gdefstor_query_result_rows GHOTIIO_DEFSTOR(gdefstor_query_result_rows)
#define gdefstor_query_result_total GHOTIIO_DEFSTOR(gdefstor_query_result_total)
#define gdefstor_result_string GHOTIIO_DEFSTOR(gdefstor_result_string)
#define gdefstor_snapshot_export GHOTIIO_DEFSTOR(gdefstor_snapshot_export)
#define gdefstor_snapshot_export_ledger                                        \
  GHOTIIO_DEFSTOR(gdefstor_snapshot_export_ledger)
#define gdefstor_snapshot_import GHOTIIO_DEFSTOR(gdefstor_snapshot_import)
#define gdefstor_snapshot_import_explain                                       \
  GHOTIIO_DEFSTOR(gdefstor_snapshot_import_explain)
#define gdefstor_snapshot_ledger GHOTIIO_DEFSTOR(gdefstor_snapshot_ledger)
#define gdefstor_snapshot_export_at GHOTIIO_DEFSTOR(gdefstor_snapshot_export_at)
#define gdefstor_snapshot_taken GHOTIIO_DEFSTOR(gdefstor_snapshot_taken)
#define gdefstor_snapshot_export_tenant                                        \
  GHOTIIO_DEFSTOR(gdefstor_snapshot_export_tenant)
#define gdefstor_snapshot_about GHOTIIO_DEFSTOR(gdefstor_snapshot_about)
#define gdefstor_snapshot_about_found                                          \
  GHOTIIO_DEFSTOR(gdefstor_snapshot_about_found)
#define gdefstor_snapshot_about_edition                                        \
  GHOTIIO_DEFSTOR(gdefstor_snapshot_about_edition)
#define gdefstor_snapshot_about_module_count                                   \
  GHOTIIO_DEFSTOR(gdefstor_snapshot_about_module_count)
#define gdefstor_snapshot_about_module                                         \
  GHOTIIO_DEFSTOR(gdefstor_snapshot_about_module)
#define gdefstor_snapshot_about_free GHOTIIO_DEFSTOR(gdefstor_snapshot_about_free)
#define gdefstor_store_destroy GHOTIIO_DEFSTOR(gdefstor_store_destroy)
#define gdefstor_write_abort GHOTIIO_DEFSTOR(gdefstor_write_abort)
#define gdefstor_write_begin GHOTIIO_DEFSTOR(gdefstor_write_begin)
#define gdefstor_write_commit GHOTIIO_DEFSTOR(gdefstor_write_commit)
#define gdefstor_diff_count GHOTIIO_DEFSTOR(gdefstor_diff_count)
#define gdefstor_diff_free GHOTIIO_DEFSTOR(gdefstor_diff_free)
#define gdefstor_diff_item GHOTIIO_DEFSTOR(gdefstor_diff_item)
#define gdefstor_draft_apply GHOTIIO_DEFSTOR(gdefstor_draft_apply)
#define gdefstor_draft_delete GHOTIIO_DEFSTOR(gdefstor_draft_delete)
#define gdefstor_draft_free GHOTIIO_DEFSTOR(gdefstor_draft_free)
#define gdefstor_draft_get GHOTIIO_DEFSTOR(gdefstor_draft_get)
#define gdefstor_draft_info GHOTIIO_DEFSTOR(gdefstor_draft_info)
#define gdefstor_draft_list GHOTIIO_DEFSTOR(gdefstor_draft_list)
#define gdefstor_schema_parse GHOTIIO_DEFSTOR(gdefstor_schema_parse)
#define gdefstor_draft_list_count GHOTIIO_DEFSTOR(gdefstor_draft_list_count)
#define gdefstor_draft_list_item GHOTIIO_DEFSTOR(gdefstor_draft_list_item)
#define gdefstor_draft_list_free GHOTIIO_DEFSTOR(gdefstor_draft_list_free)
#define gdefstor_draft_put GHOTIIO_DEFSTOR(gdefstor_draft_put)
#define gdefstor_entity_count GHOTIIO_DEFSTOR(gdefstor_entity_count)
#define gdefstor_entity_create GHOTIIO_DEFSTOR(gdefstor_entity_create)
#define gdefstor_entity_diff GHOTIIO_DEFSTOR(gdefstor_entity_diff)
#define gdefstor_entity_free GHOTIIO_DEFSTOR(gdefstor_entity_free)
#define gdefstor_entity_get GHOTIIO_DEFSTOR(gdefstor_entity_get)
#define gdefstor_entity_history GHOTIIO_DEFSTOR(gdefstor_entity_history)
#define gdefstor_entity_info GHOTIIO_DEFSTOR(gdefstor_entity_info)
#define gdefstor_entity_query GHOTIIO_DEFSTOR(gdefstor_entity_query)
#define gdefstor_entity_revert GHOTIIO_DEFSTOR(gdefstor_entity_revert)
#define gdefstor_entity_save GHOTIIO_DEFSTOR(gdefstor_entity_save)
#define gdefstor_entity_set_state GHOTIIO_DEFSTOR(gdefstor_entity_set_state)
#define gdefstor_entity_tree GHOTIIO_DEFSTOR(gdefstor_entity_tree)
#define gdefstor_history_free GHOTIIO_DEFSTOR(gdefstor_history_free)
#define gdefstor_history_revision GHOTIIO_DEFSTOR(gdefstor_history_revision)
#define gdefstor_history_revision_count \
  GHOTIIO_DEFSTOR(gdefstor_history_revision_count)
#define gdefstor_history_state GHOTIIO_DEFSTOR(gdefstor_history_state)
#define gdefstor_history_state_count \
  GHOTIIO_DEFSTOR(gdefstor_history_state_count)
#define gdefstor_keystore_create GHOTIIO_DEFSTOR(gdefstor_keystore_create)
#define gdefstor_keystore_destroy GHOTIIO_DEFSTOR(gdefstor_keystore_destroy)
#define gdefstor_keystore_erase GHOTIIO_DEFSTOR(gdefstor_keystore_erase)
#define gdefstor_keystore_ledger GHOTIIO_DEFSTOR(gdefstor_keystore_ledger)
#define gdefstor_keystore_ledger_append \
  GHOTIIO_DEFSTOR(gdefstor_keystore_ledger_append)
#define gdefstor_keystore_subject_create \
  GHOTIIO_DEFSTOR(gdefstor_keystore_subject_create)
#define gdefstor_keystore_unwrap GHOTIIO_DEFSTOR(gdefstor_keystore_unwrap)
#define gdefstor_keystore_wrap GHOTIIO_DEFSTOR(gdefstor_keystore_wrap)
#define gdefstor_ledger_count GHOTIIO_DEFSTOR(gdefstor_ledger_count)
#define gdefstor_ledger_free GHOTIIO_DEFSTOR(gdefstor_ledger_free)
#define gdefstor_ledger_row GHOTIIO_DEFSTOR(gdefstor_ledger_row)
#define gdefstor_keystore_subject_put \
  GHOTIIO_DEFSTOR(gdefstor_keystore_subject_put)
#define gdefstor_keystore_subject_sealed \
  GHOTIIO_DEFSTOR(gdefstor_keystore_subject_sealed)
#define gdefstor_keystore_secret_put GHOTIIO_DEFSTOR(gdefstor_keystore_secret_put)
#define gdefstor_keystore_secret_get GHOTIIO_DEFSTOR(gdefstor_keystore_secret_get)
#define gdefstor_keystore_export GHOTIIO_DEFSTOR(gdefstor_keystore_export)
#define gdefstor_keystore_import GHOTIIO_DEFSTOR(gdefstor_keystore_import)
#define gdefstor_keyset_parse GHOTIIO_DEFSTOR(gdefstor_keyset_parse)
#define gdefstor_keyset_taken GHOTIIO_DEFSTOR(gdefstor_keyset_taken)
#define gdefstor_keyset_count GHOTIIO_DEFSTOR(gdefstor_keyset_count)
#define gdefstor_keyset_row GHOTIIO_DEFSTOR(gdefstor_keyset_row)
#define gdefstor_keyset_free GHOTIIO_DEFSTOR(gdefstor_keyset_free)
#define gdefstor_keyset_encode GHOTIIO_DEFSTOR(gdefstor_keyset_encode)
#define gdefstor_model_dump GHOTIIO_DEFSTOR(gdefstor_model_dump)
#define gdefstor_model_hits_release GHOTIIO_DEFSTOR(gdefstor_model_hits_release)
#define gdefstor_model_rebuild GHOTIIO_DEFSTOR(gdefstor_model_rebuild)
#define gdefstor_model_scan GHOTIIO_DEFSTOR(gdefstor_model_scan)
#define gdefstor_store_open GHOTIIO_DEFSTOR(gdefstor_store_open)
#define gdefstor_tree_add GHOTIIO_DEFSTOR(gdefstor_tree_add)
#define gdefstor_tree_create GHOTIIO_DEFSTOR(gdefstor_tree_create)
#define gdefstor_tree_free GHOTIIO_DEFSTOR(gdefstor_tree_free)
#define gdefstor_tree_from_json GHOTIIO_DEFSTOR(gdefstor_tree_from_json)
#define gdefstor_tree_get GHOTIIO_DEFSTOR(gdefstor_tree_get)
#define gdefstor_tree_has_list GHOTIIO_DEFSTOR(gdefstor_tree_has_list)
#define gdefstor_tree_item GHOTIIO_DEFSTOR(gdefstor_tree_item)
#define gdefstor_tree_item_count GHOTIIO_DEFSTOR(gdefstor_tree_item_count)
#define gdefstor_tree_set GHOTIIO_DEFSTOR(gdefstor_tree_set)
#define gdefstor_tree_set_blind GHOTIIO_DEFSTOR(gdefstor_tree_set_blind)
#define gdefstor_tree_set_list GHOTIIO_DEFSTOR(gdefstor_tree_set_list)
#define gdefstor_tree_to_json GHOTIIO_DEFSTOR(gdefstor_tree_to_json)
#define gdefstor_tree_value GHOTIIO_DEFSTOR(gdefstor_tree_value)
#define gdefstor_type_declare GHOTIIO_DEFSTOR(gdefstor_type_declare)
#define gdefstor_type_field GHOTIIO_DEFSTOR(gdefstor_type_field)
#define gdefstor_type_field_count GHOTIIO_DEFSTOR(gdefstor_type_field_count)
#define gdefstor_type_find GHOTIIO_DEFSTOR(gdefstor_type_find)
#define gdefstor_type_index_state GHOTIIO_DEFSTOR(gdefstor_type_index_state)
#define gdefstor_blind_delete_subject GHOTIIO_DEFSTOR(gdefstor_blind_delete_subject)
#define gdefstor_blind_put GHOTIIO_DEFSTOR(gdefstor_blind_put)
#define gdefstor_blind_history GHOTIIO_DEFSTOR(gdefstor_blind_history)
#define gdefstor_blind_hit GHOTIIO_DEFSTOR(gdefstor_blind_hit)
#define gdefstor_blind_hits_count GHOTIIO_DEFSTOR(gdefstor_blind_hits_count)
#define gdefstor_blind_hits_free GHOTIIO_DEFSTOR(gdefstor_blind_hits_free)
#define gdefstor_subject_hit GHOTIIO_DEFSTOR(gdefstor_subject_hit)
#define gdefstor_subject_hits_count GHOTIIO_DEFSTOR(gdefstor_subject_hits_count)
#define gdefstor_subject_hits_free GHOTIIO_DEFSTOR(gdefstor_subject_hits_free)
#define gdefstor_subject_lookup GHOTIIO_DEFSTOR(gdefstor_subject_lookup)
#define gdefstor_type_free GHOTIIO_DEFSTOR(gdefstor_type_free)
#define gdefstor_type_get GHOTIIO_DEFSTOR(gdefstor_type_get)
#define gdefstor_type_name GHOTIIO_DEFSTOR(gdefstor_type_name)
#define gdefstor_record_put GHOTIIO_DEFSTOR(gdefstor_record_put)
#define gdefstor_record_delete GHOTIIO_DEFSTOR(gdefstor_record_delete)
#define gdefstor_record_get GHOTIIO_DEFSTOR(gdefstor_record_get)
#define gdefstor_record_list GHOTIIO_DEFSTOR(gdefstor_record_list)
#define gdefstor_record_list_count GHOTIIO_DEFSTOR(gdefstor_record_list_count)
#define gdefstor_record_list_item GHOTIIO_DEFSTOR(gdefstor_record_list_item)
#define gdefstor_record_list_free GHOTIIO_DEFSTOR(gdefstor_record_list_free)
#define gdefstor_counter_next GHOTIIO_DEFSTOR(gdefstor_counter_next)
#define gdefstor_counter_peek GHOTIIO_DEFSTOR(gdefstor_counter_peek)
#define gdefstor_draft_tree GHOTIIO_DEFSTOR(gdefstor_draft_tree)
#define gdefstor_entity_languages GHOTIIO_DEFSTOR(gdefstor_entity_languages)
#define gdefstor_entity_remove_language GHOTIIO_DEFSTOR(gdefstor_entity_remove_language)
#define gdefstor_entity_save_languages GHOTIIO_DEFSTOR(gdefstor_entity_save_languages)
#define gdefstor_languages_count GHOTIIO_DEFSTOR(gdefstor_languages_count)
#define gdefstor_languages_free GHOTIIO_DEFSTOR(gdefstor_languages_free)
#define gdefstor_languages_get GHOTIIO_DEFSTOR(gdefstor_languages_get)
#define gdefstor_model_outbox_append GHOTIIO_DEFSTOR(gdefstor_model_outbox_append)
#define gdefstor_model_outbox_claim GHOTIIO_DEFSTOR(gdefstor_model_outbox_claim)
#define gdefstor_model_outbox_claim_count GHOTIIO_DEFSTOR(gdefstor_model_outbox_claim_count)
#define gdefstor_model_outbox_claim_entry GHOTIIO_DEFSTOR(gdefstor_model_outbox_claim_entry)
#define gdefstor_model_outbox_claim_free GHOTIIO_DEFSTOR(gdefstor_model_outbox_claim_free)
#define gdefstor_model_outbox_delivered GHOTIIO_DEFSTOR(gdefstor_model_outbox_delivered)
#define gdefstor_model_outbox_failed GHOTIIO_DEFSTOR(gdefstor_model_outbox_failed)
#define gdefstor_model_outbox_parked GHOTIIO_DEFSTOR(gdefstor_model_outbox_parked)

/// @endcond

#endif /* GHOTI_IO_GDEFSTOR_NAMESPACE_H */

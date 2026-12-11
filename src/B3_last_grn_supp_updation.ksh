
#!/bin/ksh
#    %M% ID = %I%  %H%
#    NAME: B3_last_grn_supp_updation.ksh
#    DESC: script to update last GRN supplier in WMS for B3 facility.
#    NOTES:
#    Developed date : 30-11-2026

# =============================================================================
# Oracle Environment
# =============================================================================

export ORACLE_HOME=/ortlappbin/Orabase/wmsapp2_home/product/9.2.0.1/OraHome_WMS/6iserver
export ORACLE_SID=WMSPROD2
export PATH=$ORACLE_HOME/bin:$PATH

ORACLE_LOGIN=$RDMUSR/$RDMPWD

LOGFILE=/tmp/B3_last_grn_supp_updation_$(date +%Y%m%d).log

# =============================================================================
# Main Processing
# =============================================================================

> $LOGFILE

{
   {
      /bin/echo "SET PAUSE OFF"
      /bin/echo "SET PAGESIZE 0"
      /bin/echo "SET LINESIZE 80"
      /bin/echo "SET FEEDBACK OFF"
      /bin/echo "SET ECHO OFF"
      /bin/echo "SET TERMOUT ON"
      /bin/echo "SET SERVEROUTPUT ON SIZE 1000000"
      /bin/echo "WHENEVER OSERROR EXIT FAILURE ROLLBACK"
      /bin/echo "WHENEVER SQLERROR EXIT SQL.SQLCODE ROLLBACK"

      /bin/echo "
DECLARE
   v_item_master_updated       NUMBER := 0;
   v_item_supplier_updated     NUMBER := 0;
   v_item_supp_country_updated NUMBER := 0;

BEGIN

   FOR rec IN (
      SELECT DISTINCT td.item,
                      ol.location
        FROM rms.tran_data@rmsribadmin.world td
        JOIN rms.ordhead@rmsribadmin.world oh
          ON oh.order_no = td.ref_no_1
         AND oh.order_type <> 'DSD'
        JOIN rms.ordloc@rmsribadmin.world ol
          ON ol.order_no = oh.order_no
         AND ol.item = td.item
         AND ol.location = td.location
       WHERE td.tran_code = 20
         AND td.tran_date = TRUNC(SYSDATE)
         AND td.location IN (2021)
         AND td.timestamp =
             (SELECT MAX(td1.timestamp)
                FROM rms.tran_data@rmsribadmin.world td1
               WHERE td1.item = td.item
                 AND td1.tran_date = td.tran_date
                 AND td1.location = td.location
                 AND td1.tran_code = 20)
   )
   LOOP

      DBMS_OUTPUT.PUT_LINE('Item: ' || rec.item ||
                           ' | Location: ' || rec.location);

   END LOOP;

   DBMS_OUTPUT.PUT_LINE('ITEM_MASTER total rows updated: ' || v_item_master_updated);
   DBMS_OUTPUT.PUT_LINE('ITEM_SUPPLIER total rows updated: ' || v_item_supplier_updated);
   DBMS_OUTPUT.PUT_LINE('ITEM_SUPP_COUNTRY total rows updated: ' || v_item_supp_country_updated);

EXCEPTION
   WHEN OTHERS THEN
      ROLLBACK;
      DBMS_OUTPUT.PUT_LINE('ERROR: ' || SQLERRM);
      DBMS_OUTPUT.PUT_LINE('ERROR CODE: ' || SQLCODE);
      RAISE;

END;
/
EXIT SUCCESS
"
   } | $ORACLE_HOME/bin/sqlplus -s $ORACLE_LOGIN >> $LOGFILE 2>&1
}

SQL_STATUS=$?

# =============================================================================
# SQL*Plus Execution Status
# =============================================================================

if [ $SQL_STATUS -ne 0 ]; then
   echo "ERROR: B3 last GRN supplier update failed. Exit status: $SQL_STATUS" >> $LOGFILE
   exit 1
fi

echo "B3 last GRN supplier update completed successfully." >> $LOGFILE

exit 0

# =============================================================================
# End Main Processing
# =============================================================================
